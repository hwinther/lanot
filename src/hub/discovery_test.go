package main

import (
	"context"
	"encoding/json"
	"fmt"
	"net"
	"net/http"
	"net/netip"
	"os"
	"path/filepath"
	"slices"
	"strings"
	"sync"
	"testing"
	"time"
)

func TestDiscoveryConfig(t *testing.T) {
	// The network is the one that the firmware opens for its setup, so it is a private one in this repository already
	cfg, err := load(t, `{"discovery": {"enabled": true, "ranges": ["192.168.4.0/24"]}}`)
	if err != nil {
		t.Fatal(err)
	}
	d := cfg.Discovery
	if d.interval != 10*time.Minute || d.UDPPort != 9195 || d.HTTPPort != 8080 || d.AutoAdd || d.StateFile != "" || len(d.addresses()) != 254 {
		t.Errorf("%+v", d)
	}
	for body, want := range map[string]string{
		`"ranges": []`:                                          "needs ranges",
		`"ranges": ["192.168.4.1"]`:                             "not an IPv4 range",
		`"ranges": ["2001:db8::/120"]`:                          "not an IPv4 range",
		`"ranges": ["::ffff:192.168.4.0/120"]`:                  "not an IPv4 range",
		`"ranges": ["device.example/24"]`:                       "not an IPv4 range",
		`"ranges": ["192.168.4.1/24"]`:                          "bits after",
		`"ranges": ["192.168.0.0/16"]`:                          "more than",
		`"ranges": ["0.0.0.0/0"], "allowAnyRange": true`:        "more than",
		`"ranges": ["192.168.4.0/22", "192.168.8.0/30"]`:        "more than",
		`"ranges": ["192.168.4.0/24", "192.168.4.8/29"]`:        "overlaps",
		`"ranges": ["192.0.2.0/24"]`:                            "not a private network",
		`"ranges": ["127.0.0.0/24"]`:                            "not a private network",
		`"ranges": ["169.254.169.254/32"]`:                      "not a private network",
		`"ranges": ["100.100.100.0/24"]`:                        "not a private network",
		`"ranges": ["0.0.0.0/24"], "allowAnyRange": true`:       "no addresses of devices",
		`"ranges": ["224.0.0.0/24"], "allowAnyRange": true`:     "no addresses of devices",
		`"ranges": ["255.255.255.0/24"], "allowAnyRange": true`: "no addresses of devices",
		`"ranges": ["192.168.4.0/24"], "interval": "1s"`:        "interval",
		`"ranges": ["192.168.4.0/24"], "interval": "often"`:     "interval",
		`"ranges": ["192.168.4.0/24"], "autoadd2": true`:        "unknown field",
	} {
		if _, err := load(t, `{"discovery": {"enabled": true, `+body+`}}`); err == nil || !strings.Contains(err.Error(), want) {
			t.Errorf("%s: error %v, want %q", body, err, want)
		}
	}
	reserved := `{"devices": [{"id": "d-192-0-2-1", "address": "192.0.2.1"}], "discovery": {"enabled": %v, "ranges": ["192.168.4.0/24"]}}`
	if _, err := load(t, fmt.Sprintf(reserved, true)); err == nil {
		t.Error("the id of a discovered device was taken")
	}
	if _, err := load(t, fmt.Sprintf(reserved, false)); err != nil {
		t.Error(err)
	}
}

func TestOnlyAddressesInRanges(t *testing.T) {
	cfg := discoveryConfig{Enabled: true, Ranges: []string{"192.0.2.0/29", "198.51.100.7/32", "198.51.100.10/31"}, AllowAnyRange: true}
	if err := cfg.validate(); err != nil {
		t.Fatal(err)
	}
	var got []string
	for _, address := range cfg.addresses() {
		got = append(got, address.String())
	}
	want := "192.0.2.1 192.0.2.2 192.0.2.3 192.0.2.4 192.0.2.5 192.0.2.6 198.51.100.7 198.51.100.10 198.51.100.11"
	if strings.Join(got, " ") != want {
		t.Errorf("%v", got)
	}
	for _, address := range []string{
		"192.0.2.0", "192.0.2.7", "192.0.2.8", "198.51.100.6", "198.51.100.8", "127.0.0.1", "169.254.169.254", "::1", "::ffff:192.0.2.1",
	} {
		if cfg.contains(netip.MustParseAddr(address)) {
			t.Errorf("%s is allowed", address)
		}
	}
}

const (
	unameEsp    = "esp32 NodeTest v1.2.0 v6.1.1 nodemcu-32s ESP-IDF"
	unameMicro  = "esp32 Greenhouse01 1.29.0 v1.29.0 on 2026-08-24 Generic ESP32 module with ESP32 MicroPython"
	unamePython = "Linux-6.1 LocalTest@host #1 SMP 3.13.5 x86_64 CPython"
)

func TestParseUname(t *testing.T) {
	for text, want := range map[string]string{
		unameEsp: "NodeTest", unameMicro: "Greenhouse01", unamePython + "\r\n": "LocalTest@host",
		"":                                    "",
		"0.2.3/0.2.5":                         "",
		"HTTP/1.1 400 Bad":                    "",
		"a <b> c d e f":                       "",
		"a b\x00c d e f g":                    "",
		"a b c d \u202ee f":                   "", // turns the direction of the text around
		"a b c d \u200be f":                   "", // cannot be seen
		"a b c\nd e f":                        "",
		"a b c d \xff f":                      "",
		"a b c d " + strings.Repeat("x", 200): "",
		"a " + strings.Repeat("b", 65) + " c d e f": "",
	} {
		id, ok := parseUname(text)
		if id.device != want || ok != (want != "") {
			t.Errorf("%q: %+v %v", text, id, ok)
		}
	}
}

// lan is a network of made-up devices on 127.0.0.0/28, all on the same two ports, as real devices are.
type lan struct {
	t   *testing.T
	cfg config
	d   *discovery
	h   http.Handler
}

type lanDevice struct {
	address string
	udp     net.PacketConn
	mu      sync.Mutex
	uname   string // what it answers over UDP
	overWeb string // and over HTTP
	own     string // the name that its owner gave it
	probes  []string
	web     []string
}

func newLAN(t *testing.T) *lan {
	udp, err := net.ListenPacket("udp4", "127.0.0.2:0")
	if err != nil {
		t.Fatal(err)
	}
	defer udp.Close()
	tcp, err := net.Listen("tcp4", "127.0.0.2:0")
	if err != nil {
		t.Fatal(err)
	}
	defer tcp.Close()
	l := &lan{t: t}
	l.cfg.UI = t.TempDir()
	l.cfg.Discovery = discoveryConfig{
		Enabled: true, Ranges: []string{"127.0.0.0/28"}, AllowAnyRange: true,
		UDPPort:  uint16(udp.LocalAddr().(*net.UDPAddr).Port),
		HTTPPort: uint16(tcp.Addr().(*net.TCPAddr).Port),
	}
	return l
}

// start makes the hub, or makes it again as after a restart.
func (l *lan) start() {
	l.t.Helper()
	if err := l.cfg.validate(); err != nil {
		l.t.Fatal(err)
	}
	d, err := newDiscovery(l.cfg, newDeviceClient())
	if err != nil {
		l.t.Fatal(err)
	}
	d.pace, d.wait = time.Millisecond, 150*time.Millisecond
	handler, closeFiles, err := newHub(l.cfg, d.client, sources{staticDevices(l.cfg.Devices), d}, d, nil)
	if err != nil {
		l.t.Fatal(err)
	}
	l.t.Cleanup(closeFiles)
	l.d, l.h = d, handler
}

func (l *lan) scan() {
	l.t.Helper()
	if err := l.d.scan(l.t.Context()); err != nil {
		l.t.Fatal(err)
	}
}

func (l *lan) add(address, uname string) *lanDevice {
	l.t.Helper()
	dev := &lanDevice{address: address, uname: uname, overWeb: uname}
	udp, err := net.ListenPacket("udp4", fmt.Sprintf("%s:%d", address, l.cfg.Discovery.UDPPort))
	if err != nil {
		l.t.Fatal(err)
	}
	dev.udp = udp
	tcp, err := net.Listen("tcp4", fmt.Sprintf("%s:%d", address, l.cfg.Discovery.HTTPPort))
	if err != nil {
		l.t.Fatal(err)
	}
	server := &http.Server{ReadHeaderTimeout: time.Second, Handler: http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		dev.mu.Lock()
		defer dev.mu.Unlock()
		dev.web = append(dev.web, r.Method+" "+r.RequestURI)
		if dev.overWeb == "" {
			http.Redirect(w, r, "http://127.0.0.14:"+fmt.Sprint(l.cfg.Discovery.HTTPPort)+"/uname", http.StatusFound)
			return
		}
		value := &dev.overWeb
		if r.URL.Path == "/name" {
			if value = &dev.own; *value == "" {
				value = nil
			}
		}
		_ = json.NewEncoder(w).Encode(map[string]*string{"value": value})
	})}
	go func() { _ = server.Serve(tcp) }()
	go func() {
		buffer := make([]byte, 1024)
		for {
			n, from, err := udp.ReadFrom(buffer)
			if err != nil {
				return
			}
			dev.mu.Lock()
			dev.probes = append(dev.probes, string(buffer[:n]))
			if dev.uname != "" {
				_, _ = udp.WriteTo([]byte(dev.uname+"\r\n"), from)
			}
			dev.mu.Unlock()
		}
	}()
	l.t.Cleanup(func() {
		_ = udp.Close()
		_ = server.Close()
	})
	return dev
}

func (dev *lanDevice) answer(uname, overWeb string) {
	dev.mu.Lock()
	defer dev.mu.Unlock()
	dev.uname, dev.overWeb = uname, overWeb
}

func (dev *lanDevice) call(own string) {
	dev.mu.Lock()
	defer dev.mu.Unlock()
	dev.own = own
}

func (dev *lanDevice) asked() (probes, web string) {
	dev.mu.Lock()
	defer dev.mu.Unlock()
	return strings.Join(dev.probes, ","), strings.Join(dev.web, ",")
}

// list returns "id=name/source" for devices and "id=device/state" for found ones.
func (l *lan) list() (devices, found string) {
	l.t.Helper()
	rec := do(l.h, "GET", "/hub/v1/devices", "")
	var answer struct {
		Devices []struct{ ID, Name, Source string }
		Found   []foundDevice
	}
	if err := json.Unmarshal(rec.Body.Bytes(), &answer); err != nil || rec.Code != 200 {
		l.t.Fatalf("%d %s", rec.Code, rec.Body)
	}
	var a, b []string
	for _, d := range answer.Devices {
		a = append(a, d.ID+"="+d.Name+"/"+d.Source)
	}
	for _, d := range answer.Found {
		b = append(b, d.ID+"="+d.Device+"/"+d.State)
	}
	return strings.Join(a, ","), strings.Join(b, ",")
}

func (l *lan) expect(devices, found string) {
	l.t.Helper()
	if d, f := l.list(); d != devices || f != found {
		l.t.Errorf("devices %q, want %q; found %q, want %q", d, devices, f, found)
	}
}

const (
	discovered = "/hub/v1/discovery/d-127-0-0-2/"
	device2    = "/hub/v1/devices/d-127-0-0-2/"
)

func TestFoundDevicesWaitForApproval(t *testing.T) {
	l := newLAN(t)
	one := l.add("127.0.0.2", unameEsp)
	two := l.add("127.0.0.3", unameEsp) // the same name: devices of one kind have it
	outside := l.add("127.0.0.20", unameEsp)
	l.start()
	l.expect("", "")
	l.scan()
	l.expect("", "d-127-0-0-2=NodeTest/new,d-127-0-0-3=NodeTest/new")
	expect(t, do(l.h, "GET", "/hub/v1/devices", ""), 200,
		`"found":[{"id":"d-127-0-0-2","device":"NodeTest","address":"127.0.0.2","uname":"`+unameEsp+`","state":"new"}`)

	// The hub asks for nothing else, and passes nothing on yet
	expect(t, do(l.h, "GET", device2+"version", ""), 404, "unknown_device")
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 404, "unknown_device")
	for _, dev := range []*lanDevice{one, two} {
		if probes, web := dev.asked(); probes != "uname\r\n" || web != "GET /uname,GET /name" {
			t.Errorf("%s was asked %q and %q", dev.address, probes, web)
		}
	}
	if probes, web := outside.asked(); probes+web != "" {
		t.Errorf("an address outside the ranges was asked %q %q", probes, web)
	}

	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": " Living room "}`), 200, "{}")
	l.expect("d-127-0-0-2=Living room/discovered", "d-127-0-0-3=NodeTest/new")
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 200, "value")
	expect(t, do(l.h, "GET", device2+"reset", ""), 404, "not_found")
	expect(t, do(l.h, "GET", device2+"die", ""), 404, "not_found")
	if _, web := one.asked(); !strings.HasPrefix(web, "GET /uname,") || strings.Count(web, "/api/") != 1 ||
		strings.Contains(web, "reset") || strings.Contains(web, "die") {
		t.Error(web)
	}
	if _, web := two.asked(); web != "GET /uname,GET /name" {
		t.Error(web)
	}
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest"}`), 200, "{}")
	l.expect("d-127-0-0-2=NodeTest 127.0.0.2/discovered", "d-127-0-0-3=NodeTest/new")
	expect(t, do(l.h, "POST", discovered+"forget", "{}"), 200, "{}")
	l.expect("", "d-127-0-0-2=NodeTest/new,d-127-0-0-3=NodeTest/new")
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 404, "unknown_device")
	expect(t, do(l.h, "POST", discovered+"forget", "{}"), 200, "{}")
	l.expect("", "d-127-0-0-3=NodeTest/new")
}

func TestApprovalIsRefused(t *testing.T) {
	l := newLAN(t)
	l.cfg.AllowedHosts = []string{"example.com"} // what httptest sends
	l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	good := `{"device": "NodeTest"}`
	for _, c := range []struct {
		method, target, body string
		status               int
		headers              []string
	}{
		{"GET", discovered + "approve", "", 404, nil},
		{"POST", discovered + "approve", good, 415, []string{"Content-Type", "text/plain"}},
		{"POST", discovered + "approve", good, 403, []string{"Sec-Fetch-Site", "cross-site"}},
		{"POST", discovered + "approve", good, 403, []string{"Origin", "https://other.example"}},
		{"POST", "http://rebound.example" + discovered + "approve", good, 403, nil},
		{"POST", discovered + "forget", "{}", 403, []string{"Sec-Fetch-Site", "cross-site"}},
		{"POST", discovered + "forget", "", 400, nil},
		{"POST", discovered + "approve", "{}", 409, nil},
		{"POST", discovered + "approve", `{"device": "Greenhouse01"}`, 409, nil},
		{"POST", discovered + "approve", `{"device": "NodeTest", "address": "127.0.0.9"}`, 400, nil},
		{"POST", discovered + "approve", `{"device": "NodeTest", "name": "a\nb"}`, 400, nil},
		{"POST", discovered + "approve", `{"device": "NodeTest", "name": "` + strings.Repeat("æ", 65) + `"}`, 400, nil},
		// Nothing makes the hub take an address that a scan did not find
		{"POST", "/hub/v1/discovery/d-127-0-0-9/approve", good, 404, nil},
		{"POST", "/hub/v1/discovery/d-169-254-169-254/approve", good, 404, nil},
		{"POST", "/hub/v1/discovery/127.0.0.2/approve", good, 404, nil},
		{"POST", "/hub/v1/discovery/d-127-0-0-9/forget", "{}", 404, nil},
		{"POST", "/hub/v1/discovery/scan", "{}", 404, nil},
	} {
		if rec := do(l.h, c.method, c.target, c.body, c.headers...); rec.Code != c.status {
			t.Errorf("%s %s %.60s %v: %d %s, want %d", c.method, c.target, c.body, c.headers, rec.Code, rec.Body, c.status)
		}
	}
	l.expect("", "d-127-0-0-2=NodeTest/new")
}

func TestAnotherDeviceAtAnApprovedAddress(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")

	dev.answer(unameMicro, unameMicro)
	l.scan()
	l.expect("", "d-127-0-0-2=Greenhouse01/changed")
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 404, "unknown_device")
	// A page that still shows the old device cannot approve the new one
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest"}`), 409, "changed")

	updated := strings.Replace(unameEsp, "v1.2.0", "v1.3.0", 1) // only a new version of the first one
	dev.answer(updated, updated)
	l.scan()
	l.expect("d-127-0-0-2=Lamp/discovered", "")

	dev.answer(unameMicro, unameMicro)
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "Greenhouse01", "name": "Greenhouse"}`), 200, "")
	l.expect("d-127-0-0-2=Greenhouse/discovered", "")
}

func TestAutoAdd(t *testing.T) {
	l := newLAN(t)
	l.cfg.Discovery.AutoAdd = true
	dev := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	l.expect("d-127-0-0-2=NodeTest 127.0.0.2/discovered", "")
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 200, "")
	expect(t, do(l.h, "GET", device2+"reset", ""), 404, "")
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")
	l.expect("d-127-0-0-2=Lamp/discovered", "")
	dev.answer(unameMicro, unameMicro)
	l.scan()
	l.expect("d-127-0-0-2=Greenhouse01 127.0.0.2/discovered", "")
}

// Things that answer the probe but are not devices: no HTTP, another name there, a redirect, or not an answer at all.
func TestNotDevices(t *testing.T) {
	l := newLAN(t)
	l.add("127.0.0.2", unameEsp).answer(unameEsp, "hello")
	redirects := l.add("127.0.0.3", unameEsp)
	redirects.answer(unameEsp, "")
	garbage := l.add("127.0.0.4", "SSH-2.0")
	other := l.add("127.0.0.14", unameEsp) // where the redirect goes, and in the ranges; silent over UDP
	other.answer("", unameEsp)
	l.start()
	l.scan()
	l.expect("", "")
	if _, web := redirects.asked(); web != "GET /uname" {
		t.Error(web)
	}
	if probes, web := garbage.asked(); probes != "uname\r\n,uname\r\n" || web != "" {
		t.Errorf("%q %q", probes, web)
	}
	if probes, web := other.asked(); probes != "uname\r\n,uname\r\n" || web != "" {
		t.Errorf("%q %q", probes, web)
	}
}

// An answer from an address or port that was not asked is not looked at.
func TestAnswersFromStrangers(t *testing.T) {
	l := newLAN(t)
	stranger := l.add("127.0.0.20", unameEsp)
	other, err := net.ListenPacket("udp4", "127.0.0.3:0")
	if err != nil {
		t.Fatal(err)
	}
	defer other.Close()
	third := l.add("127.0.0.3", unameEsp)
	third.answer("", unameEsp)
	asked, err := net.ListenPacket("udp4", fmt.Sprintf("127.0.0.2:%d", l.cfg.Discovery.UDPPort))
	if err != nil {
		t.Fatal(err)
	}
	defer asked.Close()
	sent := make(chan struct{}, 8)
	go func() {
		buffer := make([]byte, 64)
		for {
			_, hub, err := asked.ReadFrom(buffer)
			if err != nil {
				return
			}
			_, _ = stranger.udp.WriteTo([]byte(unameEsp), hub)
			_, _ = other.WriteTo([]byte(unameEsp), hub)
			sent <- struct{}{}
		}
	}()
	l.start()
	l.scan()
	if len(sent) == 0 {
		t.Error("nothing was sent")
	}
	l.expect("", "")
	for _, dev := range []*lanDevice{stranger, third} {
		if _, web := dev.asked(); web != "" {
			t.Errorf("%s got %s", dev.address, web)
		}
	}
}

func TestDevicesThatStopAnswering(t *testing.T) {
	l := newLAN(t)
	one := l.add("127.0.0.2", unameEsp)
	two := l.add("127.0.0.3", unameEsp)
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")
	one.answer("", unameEsp)
	two.answer("", unameEsp)
	for range maxMisses - 1 {
		l.scan()
	}
	l.expect("d-127-0-0-2=Lamp/discovered", "d-127-0-0-3=NodeTest/new")
	l.scan()
	l.expect("d-127-0-0-2=Lamp/discovered", "") // approved ones stay; the page shows them as offline
	expect(t, do(l.h, "POST", discovered+"forget", "{}"), 200, "")
	l.expect("", "")
}

func TestBackoff(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	dev.answer(unameEsp, "not a uname")
	l.start()
	l.d.wait = 50 * time.Millisecond
	var asked []int
	for i := range 12 {
		before, _ := dev.asked()
		l.scan()
		if after, _ := dev.asked(); after != before {
			asked = append(asked, i)
		}
	}
	if !slices.Equal(asked, []int{0, 2, 6}) {
		t.Errorf("asked in scans %v", asked)
	}
}

func TestNoBackoffForApprovedDevices(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")
	dev.answer(unameEsp, "not a uname")
	l.scan()
	l.scan()
	l.expect("d-127-0-0-2=Lamp/discovered", "")
	dev.answer(unameMicro, unameMicro)
	l.scan()
	l.expect("", "d-127-0-0-2=Greenhouse01/changed")
}

func TestDevicesInTheConfigurationAreNotScanned(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.cfg.Devices = []device{{ID: "lamp", Name: "Lamp", Address: fmt.Sprintf("127.0.0.2:%d", l.cfg.Discovery.HTTPPort)}}
	l.start()
	l.scan()
	if probes, web := dev.asked(); probes+web != "" {
		t.Errorf("%q %q", probes, web)
	}
	l.expect("lamp=Lamp/config", "")
	expect(t, do(l.h, "POST", "/hub/v1/discovery/lamp/forget", "{}"), 404, "")
}

func TestApprovalsSurviveARestart(t *testing.T) {
	l := newLAN(t)
	l.add("127.0.0.2", unameEsp)
	l.cfg.Discovery.StateFile = filepath.Join(t.TempDir(), "state.json")
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Blå lampe"}`), 200, "")
	l.start()
	l.expect("d-127-0-0-2=Blå lampe/discovered", "")
	expect(t, do(l.h, "GET", device2+"uname", ""), 200, "NodeTest")
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "") // before a scan
	l.scan()
	l.expect("d-127-0-0-2=Lamp/discovered", "")

	// Ranges decide, not the file
	l.cfg.Discovery.Ranges = []string{"127.0.0.8/29"}
	l.start()
	l.expect("", "")
	l.cfg.Discovery.Ranges = []string{"127.0.0.0/28"}
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest"}`), 200, "")
	expect(t, do(l.h, "POST", discovered+"forget", `{}`), 200, "")
	l.start()
	l.expect("", "")
	if files, _ := os.ReadDir(filepath.Dir(l.cfg.Discovery.StateFile)); len(files) != 1 {
		t.Errorf("files left: %v", files)
	}
}

func TestStateFileErrors(t *testing.T) {
	l := newLAN(t)
	l.add("127.0.0.2", unameEsp)
	dir := filepath.Join(t.TempDir(), "state")
	if err := os.Mkdir(dir, 0o700); err != nil {
		t.Fatal(err)
	}
	path := filepath.Join(dir, "state.json")
	l.cfg.Discovery.StateFile = path
	l.start()
	l.scan()
	if err := os.RemoveAll(dir); err != nil {
		t.Fatal(err)
	}
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest"}`), 500, "internal")
	l.expect("", "d-127-0-0-2=NodeTest/new")
	if _, err := newDiscovery(l.cfg, newDeviceClient()); err == nil {
		t.Error("a file that cannot be written should be an error at startup")
	}

	if err := os.Mkdir(dir, 0o700); err != nil {
		t.Fatal(err)
	}
	for _, body := range []string{
		"", "{", `{"version": 2}`, `{"version": 1, "approved": {"x": {"device": "a", "name": "b"}}}`,
		`{"version": 1, "approved": {"127.0.0.2": {"device": "", "name": "b"}}}`,
	} {
		if err := os.WriteFile(path, []byte(body), 0o600); err != nil {
			t.Fatal(err)
		}
		if _, err := newDiscovery(l.cfg, newDeviceClient()); err == nil {
			t.Errorf("%q was accepted", body)
		}
		if after, _ := os.ReadFile(path); string(after) != body {
			t.Errorf("%q was overwritten", body)
		}
	}
	for _, address := range []string{"169.254.169.254", "127.0.0.20", "127.0.0.15", "::1", "::ffff:127.0.0.2"} {
		body := `{"version": 1, "approved": {"` + address + `": {"device": "NodeTest", "name": "x"}}}`
		if err := os.WriteFile(path, []byte(body), 0o600); err != nil {
			t.Fatal(err)
		}
		d, err := newDiscovery(l.cfg, newDeviceClient())
		if err != nil || len(d.devices()) != 0 {
			t.Errorf("%s: %v", address, err)
		}
	}
}

func TestRunStops(t *testing.T) {
	l := newLAN(t)
	l.start()
	ctx, cancel := context.WithCancel(t.Context())
	l.d.wait = time.Hour
	scanned := make(chan error, 1)
	go func() { scanned <- l.d.scan(ctx) }()
	stopped := make(chan struct{})
	go func() {
		l.d.run(ctx)
		close(stopped)
	}()
	time.Sleep(20 * time.Millisecond)
	cancel()
	if err := <-scanned; err != context.Canceled {
		t.Errorf("error %v", err)
	}
	<-stopped
}
