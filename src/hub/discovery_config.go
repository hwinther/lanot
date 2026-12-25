package main

import (
	"errors"
	"fmt"
	"net/netip"
	"regexp"
	"time"
)

const (
	// maxScanned is for all ranges together. It bounds how long a scan takes, and what a typing error can reach.
	maxScanned         = 1024
	minScanInterval    = time.Minute
	defaultInterval    = 10 * time.Minute
	defaultUDPPort     = 9195
	defaultFoundOnPort = 8080
)

// discoveredID is how the ids of discovered devices look, see idOf.
var discoveredID = regexp.MustCompile(`^d(-[0-9]{1,3}){4}$`)

type discoveryConfig struct {
	Enabled bool `json:"enabled"`
	// Ranges are the only addresses that the hub contacts because of discovery, such as 192.0.2.0/24.
	Ranges []string `json:"ranges"`
	// AllowAnyRange permits ranges outside the private networks of RFC 1918: public, loopback, link-local.
	AllowAnyRange bool `json:"allowAnyRange"`
	// AutoAdd uses whatever answers. Without it a person approves each device.
	AutoAdd bool `json:"autoAdd"`
	// Interval is the pause between two scans, as Go writes durations: 10m, 1h.
	Interval string `json:"interval"`
	// StateFile keeps the approvals over a restart. Empty keeps them in memory only.
	StateFile string `json:"stateFile"`
	UDPPort   uint16 `json:"udpPort"`
	HTTPPort  uint16 `json:"httpPort"`

	ranges   []netip.Prefix
	interval time.Duration
}

func (c *discoveryConfig) validate() error {
	if !c.Enabled {
		return nil
	}
	if c.UDPPort == 0 {
		c.UDPPort = defaultUDPPort
	}
	if c.HTTPPort == 0 {
		c.HTTPPort = defaultFoundOnPort
	}
	c.interval = defaultInterval
	if c.Interval != "" {
		interval, err := time.ParseDuration(c.Interval)
		if err != nil || interval < minScanInterval {
			return fmt.Errorf("interval %q should be a duration of at least %v, such as 10m", c.Interval, minScanInterval)
		}
		c.interval = interval
	}
	if len(c.Ranges) == 0 {
		return errors.New("enabled needs ranges, the addresses to look at")
	}
	c.ranges = nil
	total := 0
	for i, text := range c.Ranges {
		prefix, err := parseRange(text, c.AllowAnyRange)
		if err != nil {
			return fmt.Errorf("ranges[%d]: %w", i, err)
		}
		for _, other := range c.ranges {
			if prefix.Overlaps(other) {
				return fmt.Errorf("ranges[%d]: %s overlaps %s", i, prefix, other)
			}
		}
		total += 1 << (32 - prefix.Bits())
		if total > maxScanned {
			return fmt.Errorf("ranges: more than %d addresses together", maxScanned)
		}
		c.ranges = append(c.ranges, prefix)
	}
	return nil
}

func parseRange(text string, allowAny bool) (netip.Prefix, error) {
	prefix, err := netip.ParsePrefix(text)
	if err != nil || !prefix.Addr().Is4() {
		return prefix, fmt.Errorf("%q is not an IPv4 range such as 192.0.2.0/24", text)
	}
	if prefix != prefix.Masked() {
		return prefix, fmt.Errorf("%q has bits after the prefix; %s is the whole range", text, prefix.Masked())
	}
	// With this checked, a range lies entirely inside or outside each of the blocks below, which are all larger
	if 1<<(32-prefix.Bits()) > maxScanned {
		return prefix, fmt.Errorf("%s has more than %d addresses", prefix, maxScanned)
	}
	first := prefix.Addr()
	if b := first.As4()[0]; b == 0 || b >= 224 {
		return prefix, fmt.Errorf("%s has no addresses of devices", prefix)
	}
	if !first.IsPrivate() && !allowAny {
		return prefix, fmt.Errorf("%s is not a private network (RFC 1918); set allowAnyRange if it is really meant", prefix)
	}
	return prefix, nil
}

// contains tells whether discovery may contact an address. The first and last one of a range are left out, because
// they are normally the network and its broadcast address, except in ranges too small to have those.
func (c *discoveryConfig) contains(address netip.Addr) bool {
	for _, prefix := range c.ranges {
		if prefix.Contains(address) {
			return prefix.Bits() >= 31 || (address != prefix.Addr() && prefix.Contains(address.Next()))
		}
	}
	return false
}

// addresses returns everything that contains() allows.
func (c *discoveryConfig) addresses() []netip.Addr {
	var all []netip.Addr
	for _, prefix := range c.ranges {
		for address := prefix.Addr(); prefix.Contains(address); address = address.Next() {
			if c.contains(address) {
				all = append(all, address)
			}
		}
	}
	return all
}
