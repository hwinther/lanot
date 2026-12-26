package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"maps"
	"math/rand/v2"
	"net"
	"net/http"
	"net/netip"
	"regexp"
	"slices"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"
)

const (
	scanPasses     = 2                     // datagrams to an address that does not answer
	scanPace       = 20 * time.Millisecond // between two datagrams, whoever they are for
	scanWait       = 2 * time.Second       // for answers, after each pass
	firstScanDelay = 5 * time.Second       // at most
	confirmAtOnce  = 4
	confirmTimeout = 5 * time.Second
	maxMisses      = 3  // scans without an answer, before a device that nobody approved is dropped
	maxBackoff     = 31 // scans
	maxName        = 64
	maxUname       = 200 // the firmware writes 160 at most
)

// The command of a scan. It changes nothing, both firmwares have it, and its answer has the name of the device.
var probe = []byte("uname\r\n")

var validDeviceName = regexp.MustCompile(`^[A-Za-z0-9_.@-]{1,64}$`)

// identity is what a device says about itself. Nothing proves it: any host can answer the same.
type identity struct {
	device string // the class name of its root node, such as NodeTest. Devices of the same kind share it.
	uname  string
	// own is the name that its owner gave this one device, if any. It is only shown: approvals are for the kind above.
	own string
}

// ownName asks a device for the name that its owner gave it, and returns "" when it has none that can be shown. get is a
// request for a text. MicroPython devices do not have the command.
func ownName(id identity, get func(path string) (string, error)) string {
	if strings.HasSuffix(id.uname, " MicroPython") {
		return ""
	}
	name, err := get("name")
	if err != nil || !utf8.ValidString(name) || utf8.RuneCountInString(name) > maxName || !printable(name) {
		return ""
	}
	return strings.TrimSpace(name)
}

// parts returns the chip and the board, for people. "esp32 NodeTest v1.2.0 v6.1.1 nodemcu-32s ESP-IDF" from the C++
// firmware; MicroPython has "v1.29.0 on 2026-08-24" for the fourth word and several words for the board.
func (i identity) parts() (chip, board string) {
	words := strings.Fields(i.uname)
	if len(words) < 6 {
		return "", ""
	}
	rest := words[4 : len(words)-1]
	if len(rest) > 2 && rest[0] == "on" {
		rest = rest[2:]
	}
	return words[0], strings.Join(rest, " ")
}

// approval is what a person agreed to: this kind of device at this address.
type approval struct {
	Device string `json:"device"`
	Name   string `json:"name"`
}

type entry struct {
	seen     identity // empty when the approval is from the state file and no scan has seen the device yet
	lastSeen time.Time
	approval *approval
	misses   int
}

// see takes what answered at the address just now.
func (e *entry) see(address netip.Addr, id identity) {
	before := e.changed()
	e.seen, e.lastSeen = id, time.Now()
	if e.changed() && !before {
		log.Printf("discovery: %s was approved as %s and is now %s", address, e.approval.Device, id.device)
	}
}

// changed tells that something else than what was approved answers now.
func (e *entry) changed() bool {
	return e.approval != nil && e.seen.device != "" && e.seen.device != e.approval.Device
}

func (e *entry) approved() bool { return e.approval != nil && !e.changed() }

type backoff struct{ failures, skip int }

// discovery is a source of devices that looks for them in address ranges. See README.md for what it trusts.
//
// Every address in entries is one that cfg.contains() allows: scans only take answers from addresses they asked, and the
// state file is checked when it is read. A request of a browser only picks an entry by id and cannot add one.
type discovery struct {
	cfg    discoveryConfig
	client *deviceClient
	fixed  map[netip.Addr]bool // devices in the configuration, which need no discovery
	pace   time.Duration
	wait   time.Duration

	failing map[netip.Addr]*backoff // only used by scan()

	mu      sync.Mutex
	entries map[netip.Addr]*entry
}

func newDiscovery(cfg config, client *deviceClient) (*discovery, error) {
	d := &discovery{
		cfg: cfg.Discovery, client: client, fixed: map[netip.Addr]bool{}, pace: scanPace, wait: scanWait,
		failing: map[netip.Addr]*backoff{}, entries: map[netip.Addr]*entry{},
	}
	for _, device := range cfg.Devices {
		if address, err := netip.ParseAddrPort(device.Address); err == nil {
			d.fixed[address.Addr().Unmap()] = true
		}
	}
	if d.cfg.StateFile == "" {
		return d, nil
	}
	approvals, err := loadState(d.cfg.StateFile)
	if err != nil {
		return nil, err
	}
	for address, a := range approvals {
		if !d.cfg.contains(address) || d.fixed[address] {
			log.Printf("discovery: dropped the approval of %s, which is not in the ranges or is in devices", address)
			continue
		}
		d.entries[address] = &entry{approval: &a}
	}
	// Finds out now, and not at the first approval, whether the file can be written
	return d, saveState(d.cfg.StateFile, d.approvals())
}

// idOf is the same for an address after a restart. It is only compared, never read back into an address.
func idOf(address netip.Addr) string {
	return "d-" + strings.ReplaceAll(address.String(), ".", "-")
}

func defaultName(address netip.Addr, device string) string { return device + " " + address.String() }

// sorted calls each with the entries by address. The caller holds the lock.
func (d *discovery) sorted(each func(netip.Addr, *entry)) {
	for _, address := range slices.SortedFunc(maps.Keys(d.entries), netip.Addr.Compare) {
		each(address, d.entries[address])
	}
}

// devices returns the ones that the hub forwards to.
func (d *discovery) devices() []device {
	d.mu.Lock()
	defer d.mu.Unlock()
	var list []device
	d.sorted(func(address netip.Addr, e *entry) {
		name, named := "", false
		switch {
		case e.approved():
			name = e.approval.Name
			named = name != defaultName(address, e.approval.Device) // which approve() writes when nobody chose one
		case d.cfg.AutoAdd:
			name = defaultName(address, e.seen.device)
		default:
			return
		}
		list = append(list, device{
			ID: idOf(address), Name: name, named: named, Source: "discovered",
			Address: netip.AddrPortFrom(address, d.cfg.HTTPPort).String(),
			seen:    e.seen, lastSeen: e.lastSeen,
		})
	})
	return list
}

type foundDevice struct {
	ID      string `json:"id"`
	Device  string `json:"device"`
	Address string `json:"address"`
	Uname   string `json:"uname"`
	OwnName string `json:"ownName,omitempty"`
	// State is "new", or "changed" when another kind of device was approved at this address.
	State string `json:"state"`
	// Approved is what was approved, when the state is "changed".
	Approved *approval `json:"approved,omitempty"`
}

// found returns the devices that wait for approval. The hub does not forward to them.
func (d *discovery) found() []foundDevice {
	d.mu.Lock()
	defer d.mu.Unlock()
	list := []foundDevice{}
	d.sorted(func(address netip.Addr, e *entry) {
		if d.cfg.AutoAdd || e.approved() {
			return
		}
		one := foundDevice{ID: idOf(address), Device: e.seen.device, Address: address.String(), Uname: e.seen.uname, OwnName: e.seen.own, State: "new"}
		if e.changed() {
			was := *e.approval
			one.State, one.Approved = "changed", &was
		}
		list = append(list, one)
	})
	return list
}

var errNotFound = &apiError{http.StatusNotFound, "not_found", "The hub has not found such a device"}

// lookup finds an entry by id. The caller holds the lock.
func (d *discovery) lookup(id string) (netip.Addr, *entry, error) {
	for address, e := range d.entries {
		if idOf(address) == id {
			return address, e, nil
		}
	}
	return netip.Addr{}, nil, errNotFound
}

// told is for what a device that the hub forwards to says about itself between two scans. It adds nothing: if the
// approval is gone by now, or was never there, this does nothing.
func (d *discovery) told(id string, seen identity) {
	d.mu.Lock()
	defer d.mu.Unlock()
	if address, e, err := d.lookup(id); err == nil && (e.approval != nil || d.cfg.AutoAdd) {
		e.see(address, seen)
	}
}

// approve lets the hub forward to a device. kind is what the person saw; if a scan has found something else in the
// meantime, this fails. Approving again changes the name.
func (d *discovery) approve(id, kind, name string) error {
	name = strings.TrimSpace(name)
	if utf8.RuneCountInString(name) > maxName || strings.ContainsFunc(name, unicode.IsControl) {
		return &apiError{http.StatusBadRequest, "bad_request", fmt.Sprintf("The name must be at most %d characters on one line", maxName)}
	}
	d.mu.Lock()
	defer d.mu.Unlock()
	address, e, err := d.lookup(id)
	if err != nil {
		return err
	}
	now := e.seen.device
	if now == "" {
		now = e.approval.Device
	}
	if kind != now {
		return &apiError{http.StatusConflict, "changed", "Another kind of device answers at this address now; look at the list again"}
	}
	if name == "" {
		name = defaultName(address, kind)
	}
	return d.setApproval(address, e, &approval{Device: kind, Name: name})
}

// forget takes an approval back. A device that still answers is then found again, waiting for approval.
func (d *discovery) forget(id string) error {
	d.mu.Lock()
	defer d.mu.Unlock()
	address, e, err := d.lookup(id)
	if err != nil {
		return err
	}
	answers := e.seen.device != "" && e.misses == 0
	if e.approval == nil {
		answers = false // asked to take it off the list, until the next scan
	} else if err := d.setApproval(address, e, nil); err != nil {
		return err
	}
	if !answers {
		delete(d.entries, address)
	}
	return nil
}

// setApproval changes nothing when it cannot be stored. The caller holds the lock.
func (d *discovery) setApproval(address netip.Addr, e *entry, a *approval) error {
	old := e.approval
	e.approval = a
	if d.cfg.StateFile == "" {
		return nil
	}
	if err := saveState(d.cfg.StateFile, d.approvals()); err != nil {
		e.approval = old
		return fmt.Errorf("the approval of %s was not stored: %w", address, err)
	}
	return nil
}

func (d *discovery) approvals() map[netip.Addr]approval {
	all := map[netip.Addr]approval{}
	for address, e := range d.entries {
		if e.approval != nil {
			all[address] = *e.approval
		}
	}
	return all
}

// run scans until the context ends. Scans never overlap: the interval starts when one is done.
func (d *discovery) run(ctx context.Context) {
	pause := rand.N(firstScanDelay)
	for {
		select {
		case <-ctx.Done():
			return
		case <-time.After(pause):
		}
		if err := d.scan(ctx); err != nil && ctx.Err() == nil {
			log.Printf("discovery: %v", err)
		}
		// 10% either way, so that several hubs, or a hub and something else, do not stay in step
		pause = d.cfg.interval*9/10 + rand.N(d.cfg.interval/5)
	}
}

func (d *discovery) scan(ctx context.Context) error {
	targets := d.targets()
	answered, err := d.ask(ctx, targets)
	if err != nil {
		return err // says nothing about the devices, so nobody missed a scan
	}
	seen := d.confirm(ctx, answered)
	if ctx.Err() != nil {
		return ctx.Err()
	}
	d.update(targets, seen)
	return nil
}

// targets leaves out addresses that something answers from which then is not a device, for longer each time. Approved
// ones are always looked at, since the hub forwards to them and has to notice when they become something else.
func (d *discovery) targets() []netip.Addr {
	d.mu.Lock()
	defer d.mu.Unlock()
	return slices.DeleteFunc(d.cfg.addresses(), func(address netip.Addr) bool {
		e := d.entries[address]
		if b := d.failing[address]; b != nil && b.skip > 0 && (e == nil || e.approval == nil) {
			b.skip--
			return true
		}
		return d.fixed[address]
	})
}

// ask sends the probe to each address and returns the ones that answered. UDP costs an address without a device one
// packet and no connection. The sender of a datagram can be faked, so an answer is only a reason to look closer.
func (d *discovery) ask(ctx context.Context, targets []netip.Addr) ([]netip.Addr, error) {
	conn, err := net.ListenUDP("udp4", nil)
	if err != nil {
		return nil, err
	}
	defer conn.Close()

	var mu sync.Mutex
	silent := map[netip.Addr]bool{}
	for _, address := range targets {
		silent[address] = true
	}
	var answered []netip.Addr
	readError := make(chan error, 1)
	go func() {
		buffer := make([]byte, 1024)
		for {
			n, from, err := conn.ReadFromUDPAddrPort(buffer)
			if err != nil {
				readError <- err
				return
			}
			address := from.Addr().Unmap()
			if _, ok := parseUname(string(buffer[:n])); !ok || from.Port() != d.cfg.UDPPort {
				continue
			}
			mu.Lock()
			if silent[address] { // so not a stranger, and not twice
				delete(silent, address)
				answered = append(answered, address)
			}
			mu.Unlock()
		}
	}()

	sleep := func(pause time.Duration) error {
		select {
		case <-time.After(pause):
			return nil
		case <-ctx.Done():
			return ctx.Err()
		case err := <-readError:
			return err
		}
	}
	sent := 0
	var sendError error
	for range scanPasses {
		for _, address := range targets {
			mu.Lock()
			skip := !silent[address]
			mu.Unlock()
			if skip {
				continue
			}
			if _, err := conn.WriteToUDPAddrPort(probe, netip.AddrPortFrom(address, d.cfg.UDPPort)); err != nil {
				sendError = err
			} else {
				sent++
			}
			if err := sleep(d.pace); err != nil {
				return nil, err
			}
		}
		if err := sleep(d.wait); err != nil {
			return nil, err
		}
	}
	if sent == 0 && sendError != nil {
		return nil, fmt.Errorf("no address can be reached: %w", sendError)
	}
	mu.Lock()
	defer mu.Unlock()
	return slices.Clone(answered), nil
}

// confirm asks over HTTP, the way the hub talks to a device later. Its answer comes from whoever has the address.
func (d *discovery) confirm(ctx context.Context, addresses []netip.Addr) map[netip.Addr]identity {
	var mu sync.Mutex
	seen := map[netip.Addr]identity{}
	next := make(chan netip.Addr)
	var workers sync.WaitGroup
	for range confirmAtOnce {
		workers.Go(func() {
			for address := range next {
				if id, err := d.uname(ctx, address); err == nil {
					mu.Lock()
					seen[address] = id
					mu.Unlock()
				}
			}
		})
	}
	for _, address := range addresses {
		next <- address
	}
	close(next)
	workers.Wait()

	for _, address := range addresses {
		if _, ok := seen[address]; ok {
			delete(d.failing, address)
			continue
		}
		b := d.failing[address]
		if b == nil {
			b = &backoff{}
			d.failing[address] = b
		}
		b.failures++
		b.skip = min(1<<min(b.failures, 10)-1, maxBackoff)
	}
	return seen
}

func (d *discovery) uname(ctx context.Context, address netip.Addr) (identity, error) {
	ctx, cancel := context.WithTimeout(ctx, confirmTimeout)
	defer cancel()
	target := device{Address: netip.AddrPortFrom(address, d.cfg.HTTPPort).String()}
	get := func(path string) (string, error) {
		body, err := d.client.get(ctx, target, path, "")
		if err != nil {
			return "", err
		}
		var answer struct{ Value string }
		err = json.Unmarshal(body, &answer)
		return answer.Value, err
	}
	text, err := get("uname")
	if err != nil {
		return identity{}, err
	}
	id, ok := parseUname(text)
	if !ok {
		return identity{}, errors.New("this is not a uname")
	}
	id.own = ownName(id, get)
	return id, nil
}

// parseUname reads "esp32 NodeTest 1.2.3 v6.1.1 nodemcu-32s ESP-IDF". The version and the board may contain spaces.
func parseUname(text string) (identity, bool) {
	text = strings.TrimRight(text, "\r\n")
	fields := strings.Fields(text)
	if len(fields) < 5 || len(text) > maxUname || !utf8.ValidString(text) || !printable(text) ||
		!validDeviceName.MatchString(fields[1]) {
		return identity{}, false
	}
	return identity{device: fields[1], uname: text}, true
}

func (d *discovery) update(targets []netip.Addr, seen map[netip.Addr]identity) {
	d.mu.Lock()
	defer d.mu.Unlock()
	for _, address := range targets {
		e := d.entries[address]
		id, ok := seen[address]
		switch {
		case ok:
			if e == nil {
				e = &entry{}
				d.entries[address] = e
				log.Printf("discovery: found %s at %s", id.device, address)
			}
			e.see(address, id)
			e.misses = 0
		case e != nil:
			e.misses++
			if e.approval == nil && e.misses >= maxMisses {
				delete(d.entries, address)
			}
		}
	}
}
