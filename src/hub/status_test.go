package main

import (
	"encoding/json"
	"io"
	"net/http"
	"strings"
	"testing"
	"time"
)

type listed struct {
	ID, Name, Source, Address, Status, Device, Chip, Board, Version string
	LastSeen                                                        time.Time
}

type listAnswer struct {
	Devices []listed
	Found   []foundDevice
}

func listOf(t *testing.T, h http.Handler) listAnswer {
	t.Helper()
	rec := do(h, "GET", "/hub/v1/devices", "")
	var all listAnswer
	if err := json.Unmarshal(rec.Body.Bytes(), &all); err != nil || rec.Code != 200 {
		t.Fatalf("%d %s", rec.Code, rec.Body)
	}
	return all
}

// until asks for the list, as the page does, until it is as wanted.
func until(t *testing.T, h http.Handler, wanted func(listAnswer) bool) listAnswer {
	t.Helper()
	for range 200 {
		if all := listOf(t, h); wanted(all) {
			return all
		}
		time.Sleep(10 * time.Millisecond)
	}
	t.Fatalf("still %+v", listOf(t, h))
	return listAnswer{}
}

func hasStatus(status string) func(listAnswer) bool {
	return func(all listAnswer) bool { return len(all.Devices) == 1 && all.Devices[0].Status == status }
}

// newBoard returns a hub with one device, and a function that makes what is known old.
func newBoard(t *testing.T, address string) (http.Handler, func()) {
	t.Helper()
	h := &hub{source: staticDevices{{ID: "a", Name: "A", Address: address, Source: "config"}}, client: newDeviceClient()}
	h.status = newStatusBoard(h.client, nil)
	mux := http.NewServeMux()
	mux.HandleFunc("GET /hub/v1/devices", h.list)
	mux.HandleFunc("GET /hub/v1/devices/{id}/{path...}", h.read)
	return mux, func() {
		h.status.mu.Lock()
		defer h.status.mu.Unlock()
		h.status.known["a"].checked = time.Time{}
	}
}

func speaks(version, uname string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		value := version
		if r.URL.Path == "/uname" {
			value = uname
		}
		_ = json.NewEncoder(w).Encode(map[string]string{"value": value})
	}
}

func TestStatus(t *testing.T) {
	d := newDevice(t, speaks("1.2.0/1.2.0", unameEsp))
	h, old := newBoard(t, d.Listener.Addr().String())
	if first := listOf(t, h).Devices[0]; first.Status != statusUnknown || !first.LastSeen.IsZero() {
		t.Errorf("%+v", first)
	}
	got := until(t, h, hasStatus(statusOnline)).Devices[0]
	seen := got.LastSeen
	if time.Since(seen) > time.Minute || time.Since(seen) < 0 {
		t.Errorf("last seen %v", seen)
	}
	got.LastSeen = time.Time{}
	want := listed{
		ID: "a", Name: "A", Source: "config", Address: d.Listener.Addr().String(), Status: "online",
		Device: "NodeTest", Chip: "esp32", Board: "nodemcu-32s", Version: "1.2.0/1.2.0",
	}
	if got != want {
		t.Errorf("%+v", got)
	}
	// However many look at the list, a device is asked once
	for range 20 {
		listOf(t, h)
	}
	if d.asked() != "GET /version,GET /uname" {
		t.Error(d.asked())
	}

	d.Close()
	old()
	gone := until(t, h, hasStatus(statusOffline)).Devices[0]
	if !gone.LastSeen.Equal(seen) || gone.Board != "nodemcu-32s" || gone.Version != "1.2.0/1.2.0" {
		t.Errorf("%+v, last seen %v before", gone, seen)
	}
}

func TestStatusTextsAreBounded(t *testing.T) {
	for name, c := range map[string]struct {
		handle http.HandlerFunc
		status string
	}{
		"long":              {speaks(strings.Repeat("9", maxVersion+1), "x "+strings.Repeat("y ", 300)), statusOnline},
		"control character": {speaks("1.0\n2.0", "a b c d\x1b e f"), statusOnline},
		"turned text":       {speaks("1.0\u202e2.0", "a b c d \u202ee f"), statusOnline},
		"not a text":        {answer(200, `{"value": {"a": 1}}`), statusOnline},
		"not an object":     {answer(200, `[1]`), statusOnline},
		"not JSON":          {answer(200, `<b>`), statusOffline},
	} {
		t.Run(name, func(t *testing.T) {
			d := newDevice(t, c.handle)
			h, _ := newBoard(t, d.Listener.Addr().String())
			got := until(t, h, hasStatus(c.status)).Devices[0]
			if got.Version+got.Chip+got.Board+got.Device != "" {
				t.Errorf("%+v", got)
			}
		})
	}
}

func TestACallCountsAsSeen(t *testing.T) {
	d := newDevice(t, func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/uptime" {
			_, _ = io.WriteString(w, `{"value": "1 seconds"}`)
			return
		}
		w.WriteHeader(500)
	})
	h, _ := newBoard(t, d.Listener.Addr().String())
	if got := until(t, h, hasStatus(statusOffline)).Devices[0]; !got.LastSeen.IsZero() {
		t.Errorf("%+v", got)
	}
	expect(t, do(h, "GET", base+"uptime", ""), 200, "")
	if got := listOf(t, h).Devices[0]; got.LastSeen.IsZero() {
		t.Errorf("%+v", got)
	}
}

func TestPartsOfUname(t *testing.T) {
	for uname, want := range map[string][2]string{
		unameEsp:   {"esp32", "nodemcu-32s"},
		unameMicro: {"esp32", "Generic ESP32 module with ESP32"},
		"esp8266 NodeTest v1.2.0 v3.4 lolin-d1-mini ESP8266_RTOS_SDK": {"esp8266", "lolin-d1-mini"},
		"a b c d e": {"", ""},
		"":          {"", ""},
	} {
		if chip, board := (identity{uname: uname}).parts(); chip != want[0] || board != want[1] {
			t.Errorf("%q: %q %q", uname, chip, board)
		}
	}
}
