package main

import (
	"encoding/json"
	"errors"
	"fmt"
	"net/netip"
	"os"
	"path/filepath"
)

const stateVersion = 1

type stateFile struct {
	Version  int                     `json:"version"`
	Approved map[netip.Addr]approval `json:"approved"`
}

// loadState reads the approvals. A missing file means none. One that cannot be read is an error, because going on would
// overwrite it.
func loadState(path string) (map[netip.Addr]approval, error) {
	data, err := os.ReadFile(path)
	if errors.Is(err, os.ErrNotExist) {
		return nil, nil
	}
	if err != nil {
		return nil, err
	}
	var state stateFile
	if err := json.Unmarshal(data, &state); err != nil {
		return nil, fmt.Errorf("%s: %w", path, err)
	}
	if state.Version != stateVersion {
		return nil, fmt.Errorf("%s: version %d is not known", path, state.Version)
	}
	for address, a := range state.Approved {
		if !validDeviceName.MatchString(a.Device) || a.Name == "" {
			return nil, fmt.Errorf("%s: the approval of %s is not complete", path, address)
		}
	}
	return state.Approved, nil
}

// saveState replaces the file in one step, so that a crash leaves the old or the new one. That takes a file next to it:
// the directory has to be writable, and mounting only the file into a container does not work.
func saveState(path string, approvals map[netip.Addr]approval) error {
	data, err := json.MarshalIndent(stateFile{stateVersion, approvals}, "", "  ")
	if err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".lanot-hub-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name()) // fails after the rename, as it should
	_, err = f.Write(append(data, '\n'))
	if err := errors.Join(err, f.Sync(), f.Close()); err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}
