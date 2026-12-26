package main

import (
	"os"
	"path/filepath"
	"slices"
	"strings"
	"testing"
)

// fixture reads a file that testdata/images.sh has made with the real ota_image.py. The Dockerfile runs it; elsewhere, run it
// and set the variable.
func fixture(t *testing.T, name string) []byte {
	t.Helper()
	folder := os.Getenv("LANOT_TEST_IMAGES")
	if folder == "" {
		t.Skip("LANOT_TEST_IMAGES is not set, see testdata/images.sh")
	}
	data, err := os.ReadFile(filepath.Join(folder, name))
	if err != nil {
		t.Fatal(err)
	}
	return data
}

func fixtureKey(t *testing.T, name string) publicKey {
	t.Helper()
	key, err := parsePublicKey(string(fixture(t, name+".hex")))
	if err != nil {
		t.Fatal(err)
	}
	return key
}

var allChips = []string{"esp32", "esp32c6", "esp32s31", "esp8266"}

func TestParseImage(t *testing.T) {
	one, two := fixtureKey(t, "one"), fixtureKey(t, "two")
	for _, chip := range allChips {
		for _, c := range []struct {
			file string
			keys []publicKey
			want signature
			err  string
		}{
			{"signed", nil, signatureUnchecked, ""},
			{"signed", []publicKey{one}, signatureValid, ""},
			{"signed", []publicKey{two, one}, signatureValid, ""},
			{"signed", []publicKey{two}, "", "signed with an unknown key"},
			{"other_key", []publicKey{one}, "", "signed with an unknown key"},
			{"unsigned", nil, signatureNone, ""},
			{"unsigned", []publicKey{one}, "", "not signed"},
		} {
			img, err := parseImage(fixture(t, chip+"."+c.file), c.keys)
			if c.err != "" {
				if err == nil || err.Error() != c.err {
					t.Errorf("%s %s: %v, want %s", chip, c.file, err, c.err)
				}
				continue
			}
			if want := (image{"nodetest", chip, "board-" + chip, "v1.3.0", c.want}); err != nil || img != want {
				t.Errorf("%s %s: %+v %v", chip, c.file, img, err)
			}
		}
	}
}

func TestBadImages(t *testing.T) {
	fixture(t, "one.hex")
	files, err := filepath.Glob(filepath.Join(os.Getenv("LANOT_TEST_IMAGES"), "bad.*"))
	if err != nil || len(files) != 10 {
		t.Fatalf("%v %v", files, err)
	}
	for _, file := range files {
		if img, err := parseImage(fixture(t, filepath.Base(file)), nil); err == nil {
			t.Errorf("%s: %+v", filepath.Base(file), img)
		} else {
			t.Logf("%s: %v", filepath.Base(file), err)
		}
	}
}

// Cut off anywhere, or with any byte changed, a signed file is refused. Without a key the hub cannot see a change in the
// signature itself or the id of the key, but in everything else.
func TestDamagedImages(t *testing.T) {
	keys := []publicKey{fixtureKey(t, "one")}
	for _, chip := range allChips {
		good := fixture(t, chip+".signed")
		for length := range good {
			if _, err := parseImage(good[:length], nil); err == nil {
				t.Fatalf("%s: accepted with %d of %d bytes", chip, length, len(good))
			}
		}
		if _, err := parseImage(append(slices.Clone(good), 0), nil); err == nil {
			t.Errorf("%s: accepted with a byte behind it", chip)
		}
		trailer := len(good) - 144
		if chip == chipESP8266 {
			trailer = len(good) - 240
		}
		for at := range good {
			for _, flip := range []byte{1, 0x80, 0xff} {
				bad := slices.Clone(good)
				bad[at] ^= flip
				if _, err := parseImage(bad, keys); err == nil {
					t.Fatalf("%s: accepted with byte %d changed", chip, at)
				}
				unseen := at >= trailer+48 && at < trailer+56 || at >= len(good)-80 && at < len(good)-16 || at == trailer+10
				if _, err := parseImage(bad, nil); err == nil && !unseen {
					t.Fatalf("%s: accepted without keys, with byte %d changed", chip, at)
				}
			}
		}
	}
}

func FuzzParseImage(f *testing.F) {
	if folder := os.Getenv("LANOT_TEST_IMAGES"); folder != "" {
		for _, chip := range allChips {
			data, err := os.ReadFile(filepath.Join(folder, chip+".signed"))
			if err != nil {
				f.Fatal(err)
			}
			f.Add(data)
		}
	}
	f.Fuzz(func(t *testing.T, data []byte) {
		if img, err := parseImage(data, nil); err == nil && (strings.Count(img.slot(), "/") != 2 || strings.Contains(img.slot(), "/.")) {
			t.Errorf("%q", img.slot())
		}
	})
}

func TestPublicKeys(t *testing.T) {
	good := string(fixture(t, "one.hex"))
	for _, bad := range []string{"", good[2:], good[:128], "02" + good[2:], strings.Repeat("04", 65), good + ",", "-----BEGIN PUBLIC KEY-----"} {
		if _, err := parsePublicKey(bad); err == nil {
			t.Errorf("accepted %q", bad)
		}
	}
}

func TestOffers(t *testing.T) {
	const signed, unsigned = signatureUnchecked, signatureNone
	for _, c := range []struct {
		chip, running, offered string
		signature              signature
		relation, refused      string
	}{
		{"esp8266", "v1.2.0", "v1.3.0", signed, "newer", ""},
		{"esp8266", "v1.2.0", "v1.3.0", signatureValid, "newer", ""},
		{"esp8266", "v1.2.0-9-gabc", "v1.2.0-10-gdef", signed, "newer", ""},
		{"esp8266", "v1.2.0", "v1.3.0", unsigned, "newer", "not signed"},
		{"esp8266", "v1.3.0", "v1.3.0", signed, "same", "already installed"},
		{"esp8266", "v1.10.0", "v1.9.0", signed, "older", "the image is older than the running one"},
		{"esp8266", "v1.3.0-1-gabc", "v1.3.0", signed, "older", "the image is older than the running one"},
		{"esp8266", "v1.3.0-dirty", "v1.3.0", signed, "different", "the image is not newer than the running one"},
		{"esp8266", "abcdef0", "v1.3.0", signed, "different", "the running version has no order"},
		{"esp32", "v1.2.0", "v1.3.0", unsigned, "newer", ""},
		{"esp32", "v1.4.0", "v1.3.0", unsigned, "older", ""},
		{"esp32", "v1.3.0", "v1.3.0", unsigned, "same", "already installed"},
		{"esp32", "v1.3.0", "abcdef0", unsigned, "different", ""},
	} {
		got := image{Chip: c.chip, Version: c.offered, Signature: c.signature}.offerTo(c.running)
		if want := (offer{Version: c.offered, Signature: c.signature, Relation: c.relation, Refused: c.refused}); got != want {
			t.Errorf("%s runs %s: %+v, want %+v", c.chip, c.running, got, want)
		}
	}
}
