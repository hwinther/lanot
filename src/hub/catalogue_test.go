package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io/fs"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func put(t *testing.T, folder, name string, data []byte) {
	t.Helper()
	path := filepath.Join(folder, name)
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, data, 0o600); err != nil {
		t.Fatal(err)
	}
}

func lookAgain(c *catalogue) {
	c.mu.Lock()
	defer c.mu.Unlock()
	c.looked = time.Time{}
}

func problemsOf(c *catalogue) string {
	_, problems := c.now()
	var all []string
	for _, p := range problems {
		all = append(all, p.File+": "+p.Reason)
	}
	return strings.Join(all, "\n")
}

const espPath = "/firmware/nodetest/esp8266/board-esp8266.ota.bin"

func TestCatalogueServes(t *testing.T) {
	folder := t.TempDir()
	for _, chip := range allChips {
		put(t, folder, "nodetest/"+chip+"/board-"+chip+".ota.bin", fixture(t, chip+".signed"))
	}
	c := newCatalogue(firmwareConfig{Directory: folder})
	for _, chip := range allChips {
		want := fixture(t, chip+".signed")
		rec := do(c, "GET", "http://any.example/firmware/nodetest/"+chip+"/board-"+chip+".ota.bin", "")
		if rec.Code != 200 || !bytes.Equal(rec.Body.Bytes(), want) || rec.Header().Get("Content-Length") != fmt.Sprint(len(want)) {
			t.Errorf("%s: %d %v", chip, rec.Code, rec.Header())
		}
	}

	want := fixture(t, "esp8266.signed")
	size := len(want)
	rec := do(c, "HEAD", espPath, "")
	if rec.Code != 200 || rec.Body.Len() != 0 || rec.Header().Get("Content-Length") != fmt.Sprint(size) {
		t.Errorf("HEAD: %d %v", rec.Code, rec.Header())
	}
	for _, r := range []struct {
		header       string
		status       int
		first, after int
	}{
		{"bytes=-240", 206, size - 240, size}, // what a device sends
		{"bytes=0-15", 206, 0, 16},
		{"bytes=100-", 206, 100, size},
		{"bytes=0-99999999999", 206, 0, size},
		{"bytes=-99999999999", 206, 0, size},
		{"bytes=0-0,2-2", 200, 0, size}, // several parts: all of it
		{"bytes=0-" + strings.Repeat(",0-", 1000), 200, 0, size},
	} {
		rec := do(c, "GET", espPath, "", "Range", r.header)
		if rec.Code != r.status || !bytes.Equal(rec.Body.Bytes(), want[r.first:r.after]) {
			t.Errorf("%.40s: %d, %d bytes", r.header, rec.Code, rec.Body.Len())
		}
		if got := rec.Header().Get("Content-Range"); r.status == 206 && got != fmt.Sprintf("bytes %d-%d/%d", r.first, r.after-1, size) {
			t.Errorf("%.40s: %s", r.header, got)
		}
	}
	for _, header := range []string{"bytes=99999999999-", "bytes=5-2", "bytes=x", "bytes=-", "lines=1-2", "bytes=99999999999999999999999-"} {
		if rec := do(c, "GET", espPath, "", "Range", header); rec.Code != 416 || rec.Body.Len() > 100 {
			t.Errorf("%s: %d, %d bytes", header, rec.Code, rec.Body.Len())
		}
	}
}

// What someone without a login can try.
func TestCatalogueRefuses(t *testing.T) {
	folder := t.TempDir()
	good := fixture(t, "esp8266.signed")
	put(t, folder, "catalogue/nodetest/esp8266/board-esp8266.ota.bin", good)
	put(t, folder, "outside.ota.bin", good)
	put(t, folder, "secret", []byte("secret"))
	c := newCatalogue(firmwareConfig{Directory: filepath.Join(folder, "catalogue")})
	expect(t, do(c, "GET", espPath, ""), 200, "")
	for _, target := range []string{
		"/", "/firmware", "/firmware/", "/firmware/nodetest", "/firmware/nodetest/", "/firmware/nodetest/esp8266/",
		espPath + "/", espPath + "%00", "/" + espPath, "/firmware//nodetest/esp8266/board-esp8266.ota.bin",
		"/firmware/nodetest/esp8266/board-esp8266", "/firmware/NODETEST/esp8266/board-esp8266.ota.bin",
		"/firmware/../secret", "/firmware/..%2f..%2fsecret", "/firmware/%2e%2e/secret", "/firmware/../outside.ota.bin",
		"/firmware/..%2Foutside.ota.bin", "/firmware/nodetest/../nodetest/esp8266/board-esp8266.ota.bin",
		"/firmware/..%5coutside.ota.bin", "/etc/passwd", "/healthz", "/hub/v1/devices", "/hub/v1/firmware",
		"/firmware/../hub/v1/devices", "/index.html",
	} {
		if rec := do(c, "GET", target, ""); rec.Code != 404 || rec.Body.String() != "not found\n" {
			t.Errorf("%s: %d %.40q", target, rec.Code, rec.Body)
		}
	}
	for _, method := range []string{"POST", "PUT", "DELETE", "PATCH", "OPTIONS", "TRACE", "CONNECT", "PROPFIND"} {
		if rec := do(c, method, espPath, ""); rec.Code != 405 || rec.Header().Get("Allow") != "GET, HEAD" {
			t.Errorf("%s: %d", method, rec.Code)
		}
	}
	for range transfersAtOnce {
		c.places <- struct{}{}
	}
	expect(t, do(c, "GET", espPath, ""), 503, "")
}

func TestCatalogueFiles(t *testing.T) {
	folder := t.TempDir()
	good := fixture(t, "esp32.signed")
	put(t, folder, "nodetest/esp32/board-esp32.ota.bin", good)
	put(t, folder, "nodetest/esp32/other.ota.bin", good)
	put(t, folder, "greenhouse/esp32/board-esp32.ota.bin", good)
	put(t, folder, "nodetest/esp32c6/board-esp32c6.ota.bin", fixture(t, "esp32c6.signed")[:2000])
	put(t, folder, "nodetest/esp32/image.bin", good)
	put(t, folder, "flat.ota.bin", good)
	put(t, folder, "nodetest/esp32/.new-abc", good)
	put(t, folder, "a/b/c/deep.ota.bin", good)
	put(t, folder, "lost+found/x", nil)
	put(t, folder, "nodetest/esp32s31/large.ota.bin", make([]byte, maxImage+1))
	elsewhere := t.TempDir()
	put(t, elsewhere, "x.ota.bin", fixture(t, "esp8266.signed"))
	put(t, folder, "nodetest/esp8266/real.ota.bin", nil)
	for link, target := range map[string]string{
		"nodetest/esp8266/board-esp8266.ota.bin": filepath.Join(elsewhere, "x.ota.bin"),
		"nodetest/esp32/link.ota.bin":            "board-esp32.ota.bin",
		"linked":                                 elsewhere,
	} {
		if err := os.Symlink(target, filepath.Join(folder, link)); err != nil {
			t.Fatal(err)
		}
	}
	c := newCatalogue(firmwareConfig{Directory: folder})
	images, _ := c.now()
	if len(images) != 1 || images["nodetest/esp32/board-esp32"] == nil {
		t.Errorf("%v", images)
	}
	const wrongPlace = "not a file <device>/<chip>/<board>.ota.bin"
	const wrongName = "the name is wrong, this is nodetest/esp32/board-esp32.ota.bin"
	want := strings.Join([]string{
		"flat.ota.bin: " + wrongPlace,
		"greenhouse/esp32/board-esp32.ota.bin: " + wrongName,
		"linked: " + wrongPlace,
		"nodetest/esp32/image.bin: " + wrongPlace,
		"nodetest/esp32/link.ota.bin: " + wrongPlace,
		"nodetest/esp32/other.ota.bin: " + wrongName,
		"nodetest/esp32c6/board-esp32c6.ota.bin: not packed for updates, or cut off",
		"nodetest/esp32s31/large.ota.bin: larger than 4 MiB",
		"nodetest/esp8266/board-esp8266.ota.bin: " + wrongPlace,
		"nodetest/esp8266/real.ota.bin: not packed for updates, or cut off",
	}, "\n")
	if got := problemsOf(c); got != want {
		t.Errorf("got\n%s", got)
	}
}

func TestCatalogueLimits(t *testing.T) {
	folder := t.TempDir()
	for i := range maxEntries + 10 {
		put(t, folder, fmt.Sprintf("%04d", i), nil)
	}
	c := newCatalogue(firmwareConfig{Directory: folder})
	if _, problems := c.now(); len(problems) != maxEntries+1 {
		t.Errorf("%d problems", len(problems))
	}
}

func TestCatalogueChanges(t *testing.T) {
	cfg := firmwareConfig{Directory: filepath.Join(t.TempDir(), "not", "there")}
	c := newCatalogue(cfg)
	if images, problems := c.now(); len(images) != 0 || len(problems) != 0 {
		t.Errorf("%v %v", images, problems)
	}
	add := func(name string) {
		t.Helper()
		if said, err := addFirmware(cfg, bytes.NewReader(fixture(t, name))); err != nil {
			t.Fatalf("%s %v", said, err)
		}
	}
	version := func() string {
		lookAgain(c)
		images, problems := c.now()
		if len(problems) > 0 {
			t.Errorf("%v", problems)
		}
		if img := images["nodetest/esp8266/board-esp8266"]; img != nil {
			return img.Version
		}
		return "none"
	}
	add("esp8266.signed")
	expect(t, do(c, "GET", espPath, ""), 404, "") // looks every 10 seconds
	if got := version(); got != "v1.3.0" {
		t.Error(got)
	}
	add("esp8266.older") // the person who does this may
	if got := version(); got != "v1.2.0-7-gabcdef0" {
		t.Error(got)
	}
	if err := removeFirmware(cfg, "nodetest/esp8266/board-esp8266"); err != nil || version() != "none" {
		t.Error(err)
	}
	if err := removeFirmware(cfg, "../../outside"); err == nil {
		t.Error("removed something outside")
	}
	for _, bad := range []string{"bad.chip", "bad.board...", "bad.module"} {
		if said, err := addFirmware(cfg, bytes.NewReader(fixture(t, bad))); err == nil {
			t.Error(said)
		}
	}
	if _, err := addFirmware(cfg, bytes.NewReader(make([]byte, maxImage+1))); err != errTooLarge {
		t.Error(err)
	}
	cfg.keys = []publicKey{fixtureKey(t, "two")}
	if _, err := addFirmware(cfg, bytes.NewReader(fixture(t, "esp32.signed"))); err == nil {
		t.Error("signed with another key")
	}
	if _, err := addFirmware(firmwareConfig{}, bytes.NewReader(nil)); err == nil {
		t.Error("without a directory")
	}
	// Nothing half done is left
	_ = filepath.WalkDir(cfg.Directory, func(path string, entry fs.DirEntry, err error) error {
		if err != nil || !entry.IsDir() {
			t.Errorf("%s %v", path, err)
		}
		return nil
	})
}

func startWithFirmware(t *testing.T, device, folder string) http.Handler {
	t.Helper()
	cfg := config{UI: t.TempDir(), AllowedHosts: []string{"hub.example"}}
	devices := staticDevices{{ID: "a", Name: "A", Address: device, Source: "config"}}
	h, closeFiles, err := newHub(cfg, newDeviceClient(), devices, nil, newCatalogue(firmwareConfig{Directory: folder}))
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(closeFiles)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		r.Host = "hub.example"
		h.ServeHTTP(w, r)
	})
}

func TestFirmwareInTheAPI(t *testing.T) {
	folder := t.TempDir()
	put(t, folder, "nodetest/esp8266/board-esp8266.ota.bin", fixture(t, "esp8266.signed"))
	put(t, folder, "nodetest/esp32/wrong.ota.bin", fixture(t, "esp32.signed"))
	for uname, want := range map[string]string{
		"esp8266 NodeTest v1.2.0 v3.4 board-esp8266 ESP8266_RTOS_SDK": `{"version":"v1.3.0","signature":"unchecked","source":"directory","relation":"newer"}`,
		"esp8266 NodeTest v1.4.0 v3.4 board-esp8266 ESP8266_RTOS_SDK": `{"version":"v1.3.0","signature":"unchecked","source":"directory","relation":"older",` +
			`"refused":"the image is older than the running one"}`,
		"esp8266 NodeTest v1.2.0 v3.4 other-board ESP8266_RTOS_SDK":     "",
		"esp32 NodeTest v1.2.0 v6.1.1 board-esp8266 ESP-IDF":            "",
		"esp8266 Greenhouse v1.2.0 v3.4 board-esp8266 ESP8266_RTOS_SDK": "",
		"something else": "",
	} {
		d := newDevice(t, speaks("v1.2.0/v1.2.0", uname))
		h := startWithFirmware(t, d.Listener.Addr().String(), folder)
		until(t, h, hasStatus(statusOnline))
		var all struct {
			Devices []struct{ Firmware json.RawMessage }
		}
		if err := json.Unmarshal(do(h, "GET", "/hub/v1/devices", "").Body.Bytes(), &all); err != nil {
			t.Fatal(err)
		}
		if got := string(all.Devices[0].Firmware); got != want {
			t.Errorf("%s: %s", uname, got)
		}
	}

	h := startWithFirmware(t, "192.0.2.1:8080", folder)
	want := fmt.Sprintf(`{"images":[{"device":"nodetest","chip":"esp8266","board":"board-esp8266","version":"v1.3.0","signature":"unchecked","source":"directory",`+
		`"size":%d,"path":"%s"}],"problems":[{"source":"directory","file":"nodetest/esp32/wrong.ota.bin","reason":"the name is wrong, this is `+
		`nodetest/esp32/board-esp32.ota.bin"}]}`, len(fixture(t, "esp8266.signed")), espPath)
	if got := do(h, "GET", "/hub/v1/firmware", "").Body.String(); got != want {
		t.Errorf("%s", got)
	}
	// The images are on their own address only, and the list is behind the login
	expect(t, do(h, "GET", espPath, ""), 404, "")
	expect(t, do(h, "POST", "/hub/v1/firmware", "{}"), 404, "")
	expect(t, do(start(t, config{}, "192.0.2.1:8080"), "GET", "/hub/v1/firmware", ""), 404, "not_found")
}

// All that the page needs to update a device goes through what the hub passes on already.
func TestUpdateThroughTheHub(t *testing.T) {
	d := newDevice(t, answer(200, `{"value": "x"}`))
	h := start(t, config{}, d.Listener.Addr().String())
	expect(t, do(h, "POST", base+"api/ota/start", `{"_n": "2", "_mac": "def"}`), 200, "x")
	want := "GET /api/ota/start?_mac=def&_n=2"
	for _, reading := range []string{"mode", "progress", "error", "version", "trial"} {
		expect(t, do(h, "POST", base+"api/ota/"+reading, "{}"), 200, "x")
		want += ",GET /api/ota/" + reading
	}
	if d.asked() != want {
		t.Error(d.asked())
	}
}

func TestFirmwareConfig(t *testing.T) {
	const file = `{"firmware": {"directory": "/images", "listen": ":9000"}}`
	cfg, err := load(t, file)
	if err != nil || cfg.Firmware.Listen != ":9000" || cfg.Firmware.Directory != "/images" {
		t.Errorf("%+v %v", cfg.Firmware, err)
	}
	if cfg, err := load(t, `{"firmware": {"directory": "/images"}}`); err != nil || cfg.Firmware.Listen != ":8081" {
		t.Errorf("%+v %v", cfg.Firmware, err)
	}
	for _, bad := range []string{
		`{"firmware": {"listen": ":9000"}}`,
		`{"firmware": {"directory": "/images", "listen": ":8080"}}`,
		`{"firmware": {"directory": "/images", "publicKeys": ["04"]}}`,
		`{"firmware": {"directory": "/images", "privateKey": "x"}}`,
	} {
		if _, err := load(t, bad); err == nil {
			t.Errorf("accepted %s", bad)
		}
	}
}

func TestFirmwareServer(t *testing.T) {
	folder := t.TempDir()
	put(t, folder, "nodetest/esp8266/board-esp8266.ota.bin", fixture(t, "esp8266.signed"))
	s := httptest.NewUnstartedServer(nil)
	s.Config = newFirmwareServer(firmwareConfig{}, newCatalogue(firmwareConfig{Directory: folder}))
	s.Start()
	defer s.Close()
	resp, err := http.Get(s.URL + espPath)
	if err != nil || resp.StatusCode != 200 {
		t.Fatal(resp, err)
	}
	resp.Body.Close()
}
