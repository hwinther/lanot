package main

import (
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func load(t *testing.T, body string) (config, error) {
	t.Helper()
	path := filepath.Join(t.TempDir(), "config.json")
	if err := os.WriteFile(path, []byte(body), 0o600); err != nil {
		t.Fatal(err)
	}
	return loadConfig(path)
}

func TestLoadConfig(t *testing.T) {
	cfg, err := load(t, `{"allowedHosts": ["Hub.example"], "devices": [
		{"id": "a", "address": "192.0.2.10"},
		{"id": "b", "name": "Greenhouse", "address": "greenhouse.example:80"},
		{"id": "c", "address": "[2001:db8::1]:8080"},
		{"id": "d", "address": "2001:db8::1"}]}`)
	if err != nil {
		t.Fatal(err)
	}
	if cfg.Listen != ":8080" || cfg.UI != "/public" || cfg.AllowedHosts[0] != "hub.example" {
		t.Errorf("config %+v", cfg)
	}
	want := []device{
		{ID: "a", Name: "a", Address: "192.0.2.10:8080", Source: "config"}, {ID: "b", Name: "Greenhouse", Address: "greenhouse.example:80", Source: "config", named: true},
		{ID: "c", Name: "c", Address: "[2001:db8::1]:8080", Source: "config"}, {ID: "d", Name: "d", Address: "[2001:db8::1]:8080", Source: "config"},
	}
	for i, d := range cfg.Devices {
		if d != want[i] {
			t.Errorf("device %+v, want %+v", d, want[i])
		}
	}
	if cfg.Discovery.Enabled {
		t.Error("discovery is on without being asked for")
	}
}

func TestLoadConfigErrors(t *testing.T) {
	for body, want := range map[string]string{
		`{"device": []}`:                       "unknown field",
		`{} {}`:                                "follows",
		`{"allowedHosts": ["hub.example:80"]}`: "without a port",
		`{"devices": [{"id": "a/b", "address": "192.0.2.1"}]}`:                            "id",
		`{"devices": [{"id": "a", "address": "192.0.2.1"}, {"id": "a", "address": "x"}]}`: "twice",
		`{"devices": [{"id": "a"}]}`:                                                      "not a host",
		`{"devices": [{"id": "a", "address": "http://192.0.2.1"}]}`:                       "address",
		`{"devices": [{"id": "a", "address": "user@192.0.2.1"}]}`:                         "not a host",
		`{"devices": [{"id": "a", "address": "192.0.2.1/x"}]}`:                            "not a host",
		`{"devices": [{"id": "a", "address": "192.0.2.1:0"}]}`:                            "port",
	} {
		if _, err := load(t, body); err == nil || !strings.Contains(err.Error(), want) {
			t.Errorf("%s: error %v, want %q", body, err, want)
		}
	}
	if _, err := loadConfig(filepath.Join(t.TempDir(), "missing.json")); err == nil {
		t.Error("a missing file that was asked for should be an error")
	}
}

func TestAllowedHostsFromEnv(t *testing.T) {
	for env, want := range map[string]string{
		"Hub.example":              "file.example hub.example",
		"hub.example, two.example": "file.example hub.example two.example",
	} {
		t.Setenv(allowedHostsEnv, env)
		cfg, err := load(t, `{"allowedHosts": ["file.example"]}`)
		if got := strings.Join(cfg.AllowedHosts, " "); err != nil || got != want {
			t.Errorf("%q: %q and error %v, want %q", env, got, err, want)
		}
	}
	for _, env := range []string{"", "hub.example,", "hub.example:443"} {
		t.Setenv(allowedHostsEnv, env)
		if _, err := load(t, `{}`); err == nil || !strings.Contains(err.Error(), allowedHostsEnv) {
			t.Errorf("%q: error %v, want one about %s", env, err, allowedHostsEnv)
		}
	}
}

func TestExample(t *testing.T) {
	if _, err := loadConfig("config.example.json"); err != nil {
		t.Error(err)
	}
}
