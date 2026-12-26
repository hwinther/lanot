package main

import (
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"testing"
	"time"
)

// fakeDevice records what it is asked and answers with handle.
type fakeDevice struct {
	*httptest.Server
	mu       sync.Mutex
	requests []string
}

func newDevice(t *testing.T, handle http.HandlerFunc) *fakeDevice {
	t.Helper()
	f := &fakeDevice{}
	f.Server = httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		f.mu.Lock()
		f.requests = append(f.requests, r.Method+" "+r.RequestURI)
		f.mu.Unlock()
		handle(w, r)
	}))
	t.Cleanup(f.Close)
	return f
}

func (f *fakeDevice) asked() string {
	f.mu.Lock()
	defer f.mu.Unlock()
	return strings.Join(f.requests, ",")
}

func answer(status int, body string) http.HandlerFunc {
	return func(w http.ResponseWriter, _ *http.Request) {
		w.WriteHeader(status)
		_, _ = io.WriteString(w, body)
	}
}

func start(t *testing.T, cfg config, address string) http.Handler {
	t.Helper()
	cfg.UI = t.TempDir()
	if err := os.WriteFile(filepath.Join(cfg.UI, "index.html"), []byte("the page"), 0o600); err != nil {
		t.Fatal(err)
	}
	handler, closeFiles, err := newHub(cfg, newDeviceClient(), staticDevices{{ID: "a", Name: "Device A", Address: address, Source: "config"}}, nil, nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(closeFiles)
	return handler
}

func do(h http.Handler, method, target, body string, headers ...string) *httptest.ResponseRecorder {
	req := httptest.NewRequest(method, target, strings.NewReader(body))
	if method == http.MethodPost {
		req.Header.Set("Content-Type", "application/json")
	}
	for i := 0; i < len(headers); i += 2 {
		req.Header.Set(headers[i], headers[i+1])
	}
	rec := httptest.NewRecorder()
	h.ServeHTTP(rec, req)
	return rec
}

const base = "/hub/v1/devices/a/"

func expect(t *testing.T, rec *httptest.ResponseRecorder, status int, part string) {
	t.Helper()
	if rec.Code != status || !strings.Contains(rec.Body.String(), part) {
		t.Errorf("%d %s, want %d with %q", rec.Code, rec.Body, status, part)
	}
}

func TestPageAndHealth(t *testing.T) {
	h := start(t, config{AllowedHosts: []string{"hub.example"}}, "192.0.2.1:8080")
	rec := do(h, "GET", "/", "")
	expect(t, rec, 200, "the page")
	if got := rec.Header().Get("Content-Security-Policy"); got != "frame-ancestors 'none'" {
		t.Errorf("CSP %q", got)
	}
	expect(t, do(h, "GET", "/healthz", ""), 200, "ok") // probes use the address, not the name
	expect(t, do(h, "GET", "/missing", ""), 404, "")
}

func TestList(t *testing.T) {
	h := start(t, config{}, "192.0.2.1:8080")
	rec := do(h, "GET", "/hub/v1/devices", "")
	if got := rec.Body.String(); got != `{"devices":[{"id":"a","name":"Device A","source":"config","address":"192.0.2.1:8080","status":"unknown"}]}` {
		t.Error(got)
	}
}

func TestListWithoutDevices(t *testing.T) {
	h, closeFiles, err := newHub(config{UI: t.TempDir()}, newDeviceClient(), staticDevices(nil), nil, nil)
	if err != nil {
		t.Fatal(err)
	}
	defer closeFiles()
	expect(t, do(h, "GET", "/hub/v1/devices", ""), 200, `{"devices":[]}`)
}

func TestReadPassesTheAnswerOn(t *testing.T) {
	schema, err := os.ReadFile("../ui/test/schema.json") // what the firmware answers
	if err != nil {
		t.Fatal(err)
	}
	d := newDevice(t, answer(200, string(schema)))
	h := start(t, config{}, d.Listener.Addr().String())
	rec := do(h, "GET", base+"schema/v2", "")
	if rec.Code != 200 || rec.Body.String() != string(schema) || rec.Header().Get("Content-Type") != "application/json" {
		t.Errorf("%d %v", rec.Code, rec.Header())
	}
	if d.asked() != "GET /schema/v2" {
		t.Error(d.asked())
	}
}

func TestCommand(t *testing.T) {
	d := newDevice(t, answer(200, `{"value": true}`))
	h := start(t, config{}, d.Listener.Addr().String())
	expect(t, do(h, "POST", base+"api/led/value", `{"value": "true", "a": "-1.5|x"}`), 200, `{"value": true}`)
	expect(t, do(h, "POST", base+"api/led/on", `{}`), 200, "")
	if d.asked() != "GET /api/led/value?a=-1.5%7Cx&value=true,GET /api/led/on" {
		t.Error(d.asked())
	}
}

// The expected addresses are the ones that src/firmware/test/url_test.cpp and the README of the firmware's servers use.
func TestArgumentsAreEncoded(t *testing.T) {
	for value, want := range map[string]string{
		"a b": "a%20b", "a+b": "a%2Bb", "x&b=1": "x%26b%3D1", "a%20b": "a%2520b", "#?/": "%23%3F%2F",
		`\"<'`: "%22%3C%27", "blå bær": "bl%C3%A5%20b%C3%A6r", "€😀": "%E2%82%AC%F0%9F%98%80", "": "",
		strings.Repeat("æ", 83): strings.Repeat("%C3%A6", 83),
	} {
		d := newDevice(t, answer(200, `{"value": null}`))
		h := start(t, config{}, d.Listener.Addr().String())
		expect(t, do(h, "POST", base+"api/d/text", `{"a": "`+value+`"}`), 200, "")
		if d.asked() != "GET /api/d/text?a="+want {
			t.Errorf("%q: the device got %s", value, d.asked())
		}
	}
}

// The device checks signatures. The hub passes them on, and what the device says about them.
func TestSignedCommands(t *testing.T) {
	d := newDevice(t, answer(200, `{"value": "ok"}`))
	h := start(t, config{}, d.Listener.Addr().String())
	expect(t, do(h, "GET", base+"auth", ""), 200, "")
	expect(t, do(h, "POST", base+"reset", `{"_n": "1", "_mac": "abc"}`), 200, "ok")
	expect(t, do(h, "POST", base+"api/ota/start", `{"_n": "2", "_mac": "def"}`), 200, "ok")
	if d.asked() != "GET /auth,GET /reset?_mac=abc&_n=1,GET /api/ota/start?_mac=def&_n=2" {
		t.Error(d.asked())
	}
	for body, want := range map[string]string{
		`{"value": "Refused: wrong signature"}`: `{"error":"refused","message":"Refused: wrong signature"}`,
		"":                                      `{"error":"refused","message":"The device refused the command"}`,
		`{"value": 1}`:                          `{"error":"refused","message":"The device refused the command"}`,
	} {
		d := newDevice(t, answer(403, body))
		rec := do(start(t, config{}, d.Listener.Addr().String()), "POST", base+"reset", "{}")
		if rec.Code != 403 || rec.Body.String() != want {
			t.Errorf("%s: %d %s", body, rec.Code, rec.Body)
		}
	}
}

// None of these may reach the device.
func TestRefused(t *testing.T) {
	d := newDevice(t, answer(200, `{"value": null}`))
	h := start(t, config{}, d.Listener.Addr().String())
	many := `{"a": "` + strings.Repeat("x", 501) + `"}`
	for _, c := range []struct {
		method, target, body string
		status               int
		headers              []string
	}{
		{"GET", base + "reset", "", 404, nil},
		{"GET", base + "die", "", 404, nil},
		{"GET", base + "schema", "", 404, nil},
		{"POST", base + "die", "{}", 404, nil},
		{"POST", base + "key", `{"value": "x"}`, 404, nil},
		{"POST", base + "reset", "", 400, nil},
		{"POST", base + "reset", "{}", 403, []string{"Sec-Fetch-Site", "cross-site"}},
		{"POST", "/hub/v1/devices/b/reset", "{}", 404, nil},
		{"GET", base + "api/led/on", "", 405, nil},
		{"GET", "/hub/v1/devices/b/version", "", 404, nil},
		{"GET", "/hub/v1/devices/192.0.2.9:80/version", "", 404, nil},
		{"POST", "/hub/v1/devices/b/api/led/on", "{}", 404, nil},
		{"POST", base + "version", "{}", 404, nil},
		{"POST", base + "api/%2e%2e/reset", "{}", 404, nil},
		{"POST", base + "api/led%2Fon%3Fx=1", "{}", 404, nil},
		{"POST", base + "api/", "{}", 404, nil},
		{"DELETE", base + "api/led/on", "", 404, nil},
		{"POST", "/hub/v1/discovery/d-192-0-2-1/approve", "{}", 404, nil}, // discovery is off
		{"POST", base + "api/led/on", "", 400, nil},
		{"POST", base + "api/led/on", `{"a": 1}`, 400, nil},
		{"POST", base + "api/led/on", `{} {}`, 400, nil},
		{"POST", base + "api/led/on", `{"a": "x\r\ny"}`, 400, nil},
		{"POST", base + "api/led/on", `{"a": "x\ty"}`, 400, nil},
		{"POST", base + "api/led/on", `{"a": "\u0000"}`, 400, nil},
		{"POST", base + "api/led/on", `{"a": "\u007f"}`, 400, nil},
		{"POST", base + "api/led/on", `{"a": "\u0085"}`, 400, nil},
		{"POST", base + "api/led/on", `{"a": "` + strings.Repeat("æ", 84) + `"}`, 400, nil},
		{"POST", base + "api/led/on", `{"a&b": "x"}`, 400, nil},
		{"POST", base + "api/led/on", many, 400, nil},
		{"POST", base + "api/led/on", `{"a": "` + strings.Repeat("x", maxBody) + `"}`, 400, nil},
		{"POST", base + "api/led/on", "{}", 415, []string{"Content-Type", "text/plain"}},
		{"POST", base + "api/led/on", "{}", 415, []string{"Content-Type", "application/x-www-form-urlencoded"}},
		{"POST", base + "api/led/on", "{}", 403, []string{"Sec-Fetch-Site", "cross-site"}},
		{"POST", base + "api/led/on", "{}", 403, []string{"Sec-Fetch-Site", "same-site"}},
		{"POST", base + "api/led/on", "{}", 403, []string{"Origin", "https://other.example"}},
	} {
		if rec := do(h, c.method, c.target, c.body, c.headers...); rec.Code != c.status {
			t.Errorf("%s %s %.40s %v: %d %s, want %d", c.method, c.target, c.body, c.headers, rec.Code, rec.Body, c.status)
		}
	}
	if d.asked() != "" {
		t.Errorf("the device got %s", d.asked())
	}
}

func TestSameOriginIsAllowed(t *testing.T) {
	d := newDevice(t, answer(200, `{"value": null}`))
	h := start(t, config{}, d.Listener.Addr().String())
	expect(t, do(h, "POST", base+"api/led/on", "{}", "Sec-Fetch-Site", "same-origin"), 200, "")
	expect(t, do(h, "POST", "http://hub.example:81"+base+"api/led/on", "{}", "Origin", "http://hub.example:81"), 200, "")
}

func TestAllowedHosts(t *testing.T) {
	d := newDevice(t, answer(200, `{"value": null}`))
	h := start(t, config{AllowedHosts: []string{"hub.example", "2001:db8::1"}}, d.Listener.Addr().String())
	for host, status := range map[string]int{
		"hub.example": 200, "HUB.example:8080": 200, "[2001:db8::1]:8080": 200, "rebound.example": 403, "hub.example.evil.example": 403,
	} {
		expect(t, do(h, "GET", "http://"+host+base+"version", ""), status, "")
		expect(t, do(h, "GET", "http://"+host+"/hub/v1/devices", ""), status, "")
	}
}

func TestDeviceErrors(t *testing.T) {
	for name, c := range map[string]struct {
		handle http.HandlerFunc
		status int
		code   string
	}{
		"unknown command": {answer(404, ""), 404, "not_found"},
		"error":           {answer(500, ""), 502, "device_error"},
		"redirect": {func(w http.ResponseWriter, r *http.Request) {
			http.Redirect(w, r, "http://192.0.2.99/", http.StatusFound)
		}, 502, "device_error"},
		"not JSON": {answer(200, "<script>"), 502, "device_error"},
		"too long": {answer(200, `"`+strings.Repeat("x", maxAnswer)+`"`), 502, "device_error"},
		"broken off": {func(w http.ResponseWriter, _ *http.Request) {
			w.Header().Set("Content-Length", "100")
			_, _ = io.WriteString(w, `{"value"`)
		}, 502, "device_offline"},
	} {
		t.Run(name, func(t *testing.T) {
			d := newDevice(t, c.handle)
			expect(t, do(start(t, config{}, d.Listener.Addr().String()), "GET", base+"version", ""), c.status, c.code)
		})
	}
}

func TestOffline(t *testing.T) {
	d := newDevice(t, answer(200, ""))
	address := d.Listener.Addr().String()
	d.Close()
	rec := do(start(t, config{}, address), "POST", base+"api/net/connect", `{"password": "not-for-logs"}`)
	expect(t, rec, 502, "device_offline")
	if strings.Contains(rec.Body.String(), "not-for-logs") || strings.Contains(rec.Body.String(), address) {
		t.Errorf("the error says too much: %s", rec.Body)
	}
}

func TestTimeoutAndPlaces(t *testing.T) {
	var now, most atomic.Int32
	d := newDevice(t, func(w http.ResponseWriter, r *http.Request) {
		n := now.Add(1)
		defer now.Add(-1)
		for old := most.Load(); n > old && !most.CompareAndSwap(old, n); old = most.Load() {
		}
		select {
		case <-time.After(20 * time.Millisecond):
		case <-r.Context().Done():
		}
		_, _ = io.WriteString(w, `{"value": 1}`)
	})
	client := newDeviceClient()
	target := device{Address: d.Listener.Addr().String()}
	var wg sync.WaitGroup
	for range 8 {
		wg.Go(func() {
			if _, err := client.get(t.Context(), target, "version", ""); err != nil {
				t.Error(err)
			}
		})
	}
	wg.Wait()
	if most.Load() > requestsPerDevice {
		t.Errorf("%d requests at the same time", most.Load())
	}

	client.timeout = 5 * time.Millisecond
	_, err := client.get(t.Context(), target, "version", "")
	if e, ok := err.(*apiError); !ok || e.code != "device_offline" || e.status != 504 {
		t.Errorf("error %v", err)
	}
}
