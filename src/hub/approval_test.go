package main

import (
	"path/filepath"
	"slices"
	"strings"
	"testing"
	"time"
)

// The rules of "What the hub trusts" in README.md. The page has no part in them: these are plain requests.

const (
	discovered3 = "/hub/v1/discovery/d-127-0-0-3/"
	device3     = "/hub/v1/devices/d-127-0-0-3/"
)

func (dev *lanDevice) commands() int {
	_, web := dev.asked()
	return strings.Count(web, "/api/")
}

func TestNothingIsPassedOnBeforeApproval(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	for _, path := range readable {
		expect(t, do(l.h, "GET", device2+path, ""), 404, "unknown_device")
	}
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 404, "unknown_device")
	for range 5 { // looking at the list checks on devices, but not on this one
		l.expect("", "d-127-0-0-2=NodeTest/new")
	}
	time.Sleep(50 * time.Millisecond)
	if _, web := dev.asked(); web != "GET /uname,GET /name" { // the scan
		t.Error(web)
	}
}

// A second device that gives the name of the first, or the name that a person gave it, is another device.
func TestTheNameOfAnotherDeviceGivesNothing(t *testing.T) {
	l := newLAN(t)
	lamp := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")

	impostor := l.add("127.0.0.3", unameEsp)
	l.scan()
	l.expect("d-127-0-0-2=Lamp/discovered", "d-127-0-0-3=NodeTest/new")
	named := strings.Replace(unameEsp, "NodeTest", "Lamp", 1)
	impostor.answer(named, named)
	l.scan()
	l.expect("d-127-0-0-2=Lamp/discovered", "d-127-0-0-3=Lamp/new")

	// Not when the first one is gone either
	lamp.answer("", "not a uname")
	for range maxMisses + 1 {
		l.scan()
	}
	l.expect("d-127-0-0-2=Lamp/discovered", "d-127-0-0-3=Lamp/new")
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 200, "")
	expect(t, do(l.h, "POST", device3+"api/led/on", "{}"), 404, "unknown_device")
	if lamp.commands() != 1 || impostor.commands() != 0 {
		t.Errorf("%d commands for the lamp, %d for the other", lamp.commands(), impostor.commands())
	}

	// Approving the other one leaves the first alone
	expect(t, do(l.h, "POST", discovered3+"approve", `{"device": "Lamp", "name": "Lamp"}`), 200, "")
	l.expect("d-127-0-0-2=Lamp/discovered,d-127-0-0-3=Lamp/discovered", "")
	expect(t, do(l.h, "POST", discovered3+"forget", "{}"), 200, "")
	l.expect("d-127-0-0-2=Lamp/discovered", "d-127-0-0-3=Lamp/new")
}

// The name that a person gave a device here stays, whatever the device calls itself. Without one, its own name is shown.
func TestTheNameGivenHereComesFirst(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.cfg.Discovery.StateFile = filepath.Join(t.TempDir(), "state.json")
	l.start()
	dev.call("Kjøkken")
	l.scan()
	expect(t, do(l.h, "GET", "/hub/v1/devices", ""), 200, `"ownName":"Kjøkken","state":"new"`)
	l.expect("", "d-127-0-0-2=NodeTest/new") // still the same kind, waiting

	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest"}`), 200, "")
	until(t, l.h, func(all listAnswer) bool { return all.Devices[0].Name == "Kjøkken" })
	dev.call("Stue") // another name is not another device
	l.scan()
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 200, "")

	l.start() // from the state file: the choice of no name is kept too
	until(t, l.h, func(all listAnswer) bool { return all.Devices[0].Name == "Stue" })

	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")
	got := until(t, l.h, func(all listAnswer) bool { return all.Devices[0].OwnName == "Stue" }).Devices[0]
	if got.Name != "Lamp" || !got.Named || got.Device != "NodeTest" {
		t.Errorf("%+v", got)
	}
}

// The rest of what a device says about itself does not change its name on the page.
func TestADeviceCannotRenameItself(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest"}`), 200, "")
	other := strings.Replace(unameEsp, "nodemcu-32s", "Front-door", 1)
	dev.answer(other, other)
	l.scan()
	l.expect("d-127-0-0-2=NodeTest 127.0.0.2/discovered", "")
}

// Between two scans, the list notices that something else answers.
func TestAChangeIsNoticedBetweenScans(t *testing.T) {
	l := newLAN(t)
	dev := l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	expect(t, do(l.h, "POST", discovered+"approve", `{"device": "NodeTest", "name": "Lamp"}`), 200, "")
	dev.answer(unameMicro, unameMicro)
	all := until(t, l.h, func(all listAnswer) bool { return len(all.Devices) == 0 })
	if len(all.Found) != 1 || all.Found[0].State != "changed" || all.Found[0].Device != "Greenhouse01" ||
		all.Found[0].Approved == nil || *all.Found[0].Approved != (approval{"NodeTest", "Lamp"}) {
		t.Errorf("%+v", all.Found)
	}
	expect(t, do(l.h, "POST", device2+"api/led/on", "{}"), 404, "unknown_device")
	expect(t, do(l.h, "POST", discovered+"forget", "{}"), 200, "")
	l.expect("", "d-127-0-0-2=Greenhouse01/new")
	if dev.commands() != 0 {
		t.Error("a command was passed on")
	}
}

// A check that ends late, or one about something unknown, adds nothing.
func TestAStatusCheckAddsNothing(t *testing.T) {
	l := newLAN(t)
	l.add("127.0.0.2", unameEsp)
	l.start()
	l.scan()
	spoof := identity{device: "Spoof", uname: "esp32 Spoof v1 v1 board ESP-IDF", own: "Lamp"}
	for _, id := range []string{"d-127-0-0-2", "d-127-0-0-9", "d-169-254-169-254", "lamp", ""} {
		l.d.told(id, spoof)
	}
	l.expect("", "d-127-0-0-2=NodeTest/new")
	if ids := slices.Collect(func(yield func(string) bool) {
		for address := range l.d.entries {
			if !yield(address.String()) {
				return
			}
		}
	}); len(ids) != 1 {
		t.Error(ids)
	}
}
