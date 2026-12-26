package main

import (
	"bytes"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net"
	"os"
	"regexp"
	"strconv"
	"strings"
)

// defaultConfigPath may be missing when nothing else names a file. The hub then has no devices.
const defaultConfigPath = "/etc/lanot-hub/config.json"

// allowedHostsEnv has names for allowedHosts, separated by commas. In Kubernetes the public name is known where the hub is
// deployed, and the file is a Secret that should not have to repeat it.
const allowedHostsEnv = "LANOT_HUB_ALLOWED_HOSTS"

const defaultDevicePort = "8080"

type config struct {
	// Listen is the TCP address to listen on.
	Listen string `json:"listen"`
	// UI is the directory with the built web UI.
	UI string `json:"ui"`
	// AllowedHosts are the names, without a port, that browsers reach the hub by. Empty allows any.
	AllowedHosts []string        `json:"allowedHosts"`
	Devices      []device        `json:"devices"`
	Discovery    discoveryConfig `json:"discovery"`
	Firmware     firmwareConfig  `json:"firmware"`
}

var (
	validID   = regexp.MustCompile(`^[A-Za-z0-9_-]{1,64}$`)
	validHost = regexp.MustCompile(`^[A-Za-z0-9]([A-Za-z0-9.-]*[A-Za-z0-9])?$`)
)

func loadConfig(path string) (config, error) {
	cfg := config{Listen: ":8080", UI: "/public"}
	if path == "" {
		path = os.Getenv("LANOT_HUB_CONFIG")
	}
	explicit := path != ""
	if !explicit {
		path = defaultConfigPath
	}
	data, err := os.ReadFile(path)
	if !explicit && errors.Is(err, os.ErrNotExist) {
		return cfg, cfg.addHostsFromEnv()
	}
	if err != nil {
		return cfg, err
	}
	dec := json.NewDecoder(bytes.NewReader(data))
	dec.DisallowUnknownFields()
	if err := dec.Decode(&cfg); err != nil {
		return cfg, fmt.Errorf("%s: %w", path, err)
	}
	if _, err := dec.Token(); !errors.Is(err, io.EOF) {
		return cfg, fmt.Errorf("%s: something follows the configuration", path)
	}
	if err := cfg.validate(); err != nil {
		return cfg, err
	}
	return cfg, cfg.addHostsFromEnv()
}

// addHostsFromEnv adds to the names of the file. A variable that is set but empty is an error: whoever set it wanted a
// restriction, and an empty list would mean none.
func (c *config) addHostsFromEnv() error {
	text, ok := os.LookupEnv(allowedHostsEnv)
	if !ok {
		return nil
	}
	for name := range strings.SplitSeq(text, ",") {
		host, err := parseAllowedHost(strings.TrimSpace(name))
		if err != nil {
			return fmt.Errorf("%s: %w", allowedHostsEnv, err)
		}
		c.AllowedHosts = append(c.AllowedHosts, host)
	}
	return nil
}

func parseAllowedHost(host string) (string, error) {
	if _, port, err := net.SplitHostPort(host); host == "" || (err == nil && port != "") {
		return "", fmt.Errorf("%q should be a name without a port", host)
	}
	return strings.ToLower(strings.Trim(host, "[]")), nil
}

func (c *config) validate() error {
	for i, text := range c.AllowedHosts {
		host, err := parseAllowedHost(text)
		if err != nil {
			return fmt.Errorf("allowedHosts[%d]: %w", i, err)
		}
		c.AllowedHosts[i] = host
	}
	if err := c.Discovery.validate(); err != nil {
		return fmt.Errorf("discovery: %w", err)
	}
	if err := c.Firmware.validate(c.Listen); err != nil {
		return fmt.Errorf("firmware: %w", err)
	}
	seen := map[string]bool{}
	for i := range c.Devices {
		d := &c.Devices[i]
		if !validID.MatchString(d.ID) {
			return fmt.Errorf("devices[%d]: id %q must be 1 to 64 letters, digits, - or _", i, d.ID)
		}
		if seen[d.ID] {
			return fmt.Errorf("devices[%d]: id %q is used twice", i, d.ID)
		}
		if c.Discovery.Enabled && discoveredID.MatchString(d.ID) {
			return fmt.Errorf("devices[%d]: id %q looks like the one of a discovered device", i, d.ID)
		}
		seen[d.ID] = true
		d.named = d.Name != ""
		if !d.named {
			d.Name = d.ID
		}
		address, err := parseAddress(d.Address)
		if err != nil {
			return fmt.Errorf("devices[%d]: %w", i, err)
		}
		d.Address = address
		d.Source = "config"
	}
	return nil
}

// parseAddress takes a host name or IP address, with or without a port, and returns it with one.
func parseAddress(text string) (string, error) {
	host, port, err := net.SplitHostPort(text)
	if err != nil {
		host, port = strings.Trim(text, "[]"), defaultDevicePort
	}
	if net.ParseIP(host) == nil && !validHost.MatchString(host) {
		return "", fmt.Errorf("address %q is not a host or host:port", text)
	}
	if n, err := strconv.ParseUint(port, 10, 16); err != nil || n == 0 {
		return "", fmt.Errorf("address %q has an invalid port", text)
	}
	return net.JoinHostPort(host, port), nil
}
