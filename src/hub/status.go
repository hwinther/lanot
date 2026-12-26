package main

import (
	"context"
	"encoding/json"
	"strings"
	"sync"
	"time"
	"unicode"
	"unicode/utf8"
)

const (
	checkEvery    = 15 * time.Second // while somebody looks at the list
	checkTimeout  = 5 * time.Second
	checksAtOnce  = 16
	maxVersion    = 64
	statusUnknown = "unknown" // not asked yet
	statusOnline  = "online"
	statusOffline = "offline"
)

// health is what the hub knows about a device that it forwards to. The texts come from the device.
type health struct {
	status   string
	seen     identity
	version  string
	lastSeen time.Time
	checked  time.Time
	checking bool
}

// statusBoard asks devices how they are, but only while somebody looks at the list, and once however many look.
type statusBoard struct {
	client *deviceClient
	// told gets what a device says it is, so that discovery does not have to wait for its next scan to notice another
	// kind of device. Can be nil.
	told   func(id string, seen identity)
	places chan struct{}

	mu    sync.Mutex
	known map[string]*health // by the id of the device
}

func newStatusBoard(client *deviceClient, told func(string, identity)) *statusBoard {
	return &statusBoard{client: client, told: told, places: make(chan struct{}, checksAtOnce), known: map[string]*health{}}
}

// look returns what is known now, by id, and starts new checks in the background where that is old. devices has to be
// everything that the hub forwards to: the rest is forgotten, and nothing else is ever asked.
func (b *statusBoard) look(devices []device) map[string]health {
	b.mu.Lock()
	defer b.mu.Unlock()
	known := make(map[string]*health, len(devices))
	now := make(map[string]health, len(devices))
	for _, d := range devices {
		h := b.known[d.ID]
		if h == nil {
			h = &health{status: statusUnknown}
		}
		known[d.ID] = h
		if !h.checking && time.Since(h.checked) >= checkEvery {
			h.checking = true
			go b.check(d, h)
		}
		copied := *h
		if d.seen.device != "" {
			copied.seen = d.seen // from a scan or from told(), so not older
		}
		if d.lastSeen.After(copied.lastSeen) {
			copied.lastSeen = d.lastSeen
		}
		now[d.ID] = copied
	}
	b.known = known
	return now
}

func (b *statusBoard) check(d device, h *health) {
	b.places <- struct{}{}
	defer func() { <-b.places }()
	version, err := b.ask(d, "version")
	var seen identity
	isDevice := false
	if err == nil {
		if text, err := b.ask(d, "uname"); err == nil {
			seen, isDevice = parseUname(text)
		}
		if isDevice {
			seen.own = ownName(seen, func(path string) (string, error) { return b.ask(d, path) })
		}
	}
	if isDevice && b.told != nil {
		b.told(d.ID, seen)
	}

	b.mu.Lock()
	defer b.mu.Unlock()
	h.checking, h.checked = false, time.Now()
	if err != nil {
		h.status = statusOffline
		return
	}
	h.status, h.lastSeen, h.version = statusOnline, h.checked, ""
	if utf8.RuneCountInString(version) <= maxVersion && printable(version) {
		h.version = version
	}
	if isDevice {
		h.seen = seen
	}
}

func (b *statusBoard) ask(d device, path string) (string, error) {
	ctx, cancel := context.WithTimeout(context.Background(), checkTimeout)
	defer cancel()
	body, err := b.client.get(ctx, d, path, "")
	if err != nil {
		return "", err
	}
	var answer struct{ Value string }
	// Something that answers, but not with a text, is still online. The text is then empty.
	_ = json.Unmarshal(body, &answer)
	return answer.Value, nil
}

// answered notes that a call which was passed on got an answer.
func (b *statusBoard) answered(id string) {
	b.mu.Lock()
	defer b.mu.Unlock()
	if h := b.known[id]; h != nil {
		h.lastSeen = time.Now()
	}
}

// renamed makes the next look at the list check on a device again, since it is called something else now.
func (b *statusBoard) renamed(id string) {
	b.mu.Lock()
	defer b.mu.Unlock()
	if h := b.known[id]; h != nil {
		h.checked = time.Time{}
	}
}

// printable refuses control characters, and invisible ones that change the direction of the text around them.
func printable(text string) bool {
	return !strings.ContainsFunc(text, func(r rune) bool { return !unicode.IsPrint(r) })
}
