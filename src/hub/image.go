package main

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/sha256"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"math/big"
	"regexp"
	"slices"
	"strconv"
	"strings"
)

// Reads images for updates over the network: what src/firmware/components/prometheus_ota/FORMAT.md describes, with the
// rules of the devices (image_trailer.cpp, update_rules.cpp) and of src/firmware/tools/ota_image.py.

const (
	trailerHeader = 64
	trailerNames  = 3 * 32
	trailerFooter = 16
	appDescMagic  = 0xabcd5432
	appDescOffset = 32  // ESP32 family
	boardOffset   = 288 // ESP32 family
	chipESP8266   = "esp8266"
)

var (
	boardMagic = []byte("LANOTBRD")
	// Those that uname, `{target}` in the configuration of a device and the tools use, by the number in the image
	chips = map[uint16]string{0x0000: "esp32", 0x000d: "esp32c6", 0x0020: "esp32s31"}
	// They become a part of an address, so a dot cannot be the first character
	validImageDevice = regexp.MustCompile(`^[a-z0-9_-]{1,31}$`)
	validBoard       = regexp.MustCompile(`^[A-Za-z0-9_-][A-Za-z0-9._-]{0,22}$`)
	releaseVersion   = regexp.MustCompile(`^v?(\d{1,9})\.(\d{1,9})\.(\d{1,9})(?:-(\d{1,9})-g[0-9a-f]+)?(?:-dirty)?$`)
)

// signature is what the hub knows about the signature of an image.
type signature string

const (
	signatureNone      signature = "none"
	signatureUnchecked signature = "unchecked" // there is one, and the hub has no public key to check it with
	signatureValid     signature = "valid"
)

// image is what a file says about itself.
type image struct {
	Device    string    `json:"device"` // in lower case, such as nodetest: the project without "lanot-" and the chip
	Chip      string    `json:"chip"`
	Board     string    `json:"board"`
	Version   string    `json:"version"`
	Signature signature `json:"signature"`
}

// slot names the devices that an image is for: one image for each.
func (i image) slot() string { return i.Device + "/" + i.Chip + "/" + i.Board }

// parseImage accepts what a device accepts, as far as that can be told without the device. With keys, the image also has to be
// signed with one of them.
func parseImage(file []byte, keys []publicKey) (image, error) {
	if len(file) < trailerHeader+trailerFooter || string(file[len(file)-4:]) != "LNTE" {
		return image{}, errors.New("not packed for updates, or cut off")
	}
	footer := file[len(file)-trailerFooter:]
	length := uint64(binary.LittleEndian.Uint32(footer))
	if length < trailerHeader+trailerFooter || length > uint64(len(file)) || !zeros(footer[4:12]) {
		return image{}, errors.New("broken trailer")
	}
	payload, trailer := file[:uint64(len(file))-length], file[uint64(len(file))-length:]
	if string(trailer[:8]) != "LANOTIMG" {
		return image{}, errors.New("broken trailer")
	}
	format := trailer[8]
	header := trailerHeader
	switch format {
	case 1:
	case 3:
		header += trailerNames
	default:
		return image{}, fmt.Errorf("trailer of version %d, which is not known", format)
	}
	signatureLength := int(binary.LittleEndian.Uint16(trailer[56:]))
	padded := (signatureLength + 15) &^ 15
	if len(trailer) != header+padded+trailerFooter || !zeros(trailer[header+signatureLength:header+padded]) ||
		trailer[11] != 0 || !zeros(trailer[58:64]) || uint64(binary.LittleEndian.Uint32(trailer[12:])) != uint64(len(payload)) {
		return image{}, errors.New("broken trailer")
	}
	algorithm := trailer[10]
	if algorithm == 0 && (signatureLength != 0 || !zeros(trailer[48:56])) {
		return image{}, errors.New("broken trailer")
	}
	if trailer[9] != 1 {
		return image{}, errors.New("not a firmware image, but something else")
	}
	if digest := sha256.Sum256(payload); !bytes.Equal(digest[:], trailer[16:48]) {
		return image{}, errors.New("wrong checksum")
	}

	img, err := describePayload(payload, format)
	if err != nil {
		return image{}, err
	}
	if format == 3 {
		project, ok1 := name32(trailer[64:])
		version, ok2 := name32(trailer[96:])
		board, ok3 := name32(trailer[128:])
		if !ok1 || !ok2 || !ok3 || board != img.Board || version != img.Version || project != "lanot-"+img.Device+"-"+chipESP8266 {
			return image{}, errors.New("the trailer is about another image")
		}
		if _, ok := parseRelease(img.Version); !ok {
			return image{}, fmt.Errorf("no device would take the version %q", img.Version)
		}
	}
	img.Signature, err = checkSignature(algorithm, trailer[:header], trailer[48:56], trailer[header:header+signatureLength], keys)
	return img, err
}

// describePayload reads the names in the firmware itself.
func describePayload(payload []byte, format byte) (image, error) {
	if len(payload) < 16 || payload[0] != 0xe9 || len(payload)%16 != 0 {
		return image{}, errors.New("not a firmware image")
	}
	at := bytes.Index(payload, boardMagic)
	if at < 0 || len(payload)-at < 40 || bytes.Count(payload, boardMagic) != 1 {
		return image{}, errors.New("it does not say which board it is for")
	}
	board, ok := name32(payload[at+8:])
	if !ok || !validBoard.MatchString(board) {
		return image{}, errors.New("it does not say which board it is for")
	}

	description, chip := appDescription(payload)
	if (chip == chipESP8266) != (format == 3) {
		return image{}, errors.New("the trailer is not of the version that this chip reads")
	}
	if description < 0 || (chip != chipESP8266 && at != boardOffset) {
		return image{}, errors.New("not a firmware image")
	}
	if chip == "" {
		return image{}, errors.New("for a chip that the hub does not know")
	}
	version, ok1 := name32(payload[description+16:])
	project, ok2 := name32(payload[description+48:])
	device, ok3 := strings.CutPrefix(project, "lanot-")
	if chip == chipESP8266 && ok3 {
		device, ok3 = strings.CutSuffix(device, "-"+chipESP8266)
	}
	if !ok1 || !ok2 || !ok3 || !validImageDevice.MatchString(device) {
		return image{}, errors.New("it does not say which device and version it is")
	}
	return image{Device: device, Chip: chip, Board: board, Version: version}, nil
}

// appDescription finds esp_app_desc_t. It is at a fixed place, except on ESP8266, where it is at the start of the segment with
// the constants. The result is -1 when there is none, and the chip is empty if it is not known.
func appDescription(payload []byte) (offset int, chip string) {
	const size = 80 // up to the project name
	is := func(at int) bool {
		return at+size <= len(payload) && binary.LittleEndian.Uint32(payload[at:]) == appDescMagic
	}
	if is(appDescOffset) {
		return appDescOffset, chips[binary.LittleEndian.Uint16(payload[12:])]
	}
	at := 8
	for range payload[1] {
		if at+8 > len(payload) {
			break
		}
		length := uint64(binary.LittleEndian.Uint32(payload[at+4:]))
		at += 8
		for start := at; start < at+32; start += 4 {
			if is(start) {
				return start, chipESP8266
			}
		}
		if length > uint64(len(payload)-at) {
			break
		}
		at += int(length)
	}
	return -1, ""
}

// name32 reads a field of 32 bytes: printable ASCII without spaces, and nothing but zeros behind it, at least one.
func name32(field []byte) (string, bool) {
	field = field[:32]
	end := bytes.IndexByte(field, 0)
	if end <= 0 || !zeros(field[end:]) {
		return "", false
	}
	for _, c := range field[:end] {
		if c <= ' ' || c >= 0x7f {
			return "", false
		}
	}
	return string(field[:end]), true
}

func zeros(data []byte) bool {
	return !slices.ContainsFunc(data, func(b byte) bool { return b != 0 })
}

// publicKey is a P-256 key, as the 65 bytes that `ota_image.py public-key` prints.
type publicKey struct {
	key *ecdsa.PublicKey
	id  [8]byte
}

func parsePublicKey(text string) (publicKey, error) {
	raw, err := hex.DecodeString(text)
	if err == nil {
		var key *ecdsa.PublicKey
		if key, err = ecdsa.ParseUncompressedPublicKey(elliptic.P256(), raw); err == nil {
			digest := sha256.Sum256(raw)
			return publicKey{key, [8]byte(digest[:8])}, nil
		}
	}
	return publicKey{}, errors.New("this is not what `ota_image.py public-key` prints")
}

func checkSignature(algorithm byte, signed, keyID, signature []byte, keys []publicKey) (signature, error) {
	switch {
	case algorithm == 0 && len(keys) == 0:
		return signatureNone, nil
	case algorithm == 0:
		return "", errors.New("not signed")
	case algorithm == 1 && len(signature) != 64:
		return "", errors.New("broken trailer")
	case len(keys) == 0:
		return signatureUnchecked, nil
	case algorithm != 1:
		return "", errors.New("unknown signature algorithm")
	}
	for _, k := range keys {
		if !bytes.Equal(k.id[:], keyID) {
			continue
		}
		digest := sha256.Sum256(signed)
		r, s := new(big.Int).SetBytes(signature[:32]), new(big.Int).SetBytes(signature[32:])
		if !ecdsa.Verify(k.key, digest[:], r, s) {
			return "", errors.New("wrong signature")
		}
		return signatureValid, nil
	}
	return "", errors.New("signed with an unknown key")
}

// parseRelease reads a version as `git describe` writes it: v1.2.3 or v1.2.3-45-gabcdef0, with or without -dirty. Others have no
// order.
func parseRelease(version string) (numbers [4]int, ok bool) {
	parts := releaseVersion.FindStringSubmatch(version)
	if parts == nil {
		return numbers, false
	}
	for i, text := range parts[1:] {
		if text != "" {
			numbers[i], _ = strconv.Atoi(text) // at most nine digits
		}
	}
	return numbers, true
}

// offer is what the catalogue has for a device.
type offer struct {
	Version   string    `json:"version"`
	Signature signature `json:"signature"`
	Source    string    `json:"source"` // "directory" or "release"
	// Relation of that version to the one that runs: "newer", "older", "same", or "different" if they have no order.
	Relation string `json:"relation"`
	// Refused is why the device will not install it, or empty if the hub knows no reason.
	Refused string `json:"refused,omitempty"`
}

// offerTo compares an image with what runs. ESP8266 only takes a signed image with a newer version, the others any other image.
func (i image) offerTo(running string) offer {
	o := offer{Version: i.Version, Signature: i.Signature, Relation: "different"}
	mine, ok1 := parseRelease(running)
	theirs, ok2 := parseRelease(i.Version)
	order := slices.Compare(theirs[:], mine[:])
	switch {
	case i.Version == running:
		o.Relation = "same"
	case ok1 && ok2 && order > 0:
		o.Relation = "newer"
	case ok1 && ok2 && order < 0:
		o.Relation = "older"
	}
	switch {
	case o.Relation == "same":
		o.Refused = "already installed"
	case i.Chip != chipESP8266:
	case i.Signature == signatureNone:
		o.Refused = "not signed"
	case !ok1:
		o.Refused = "the running version has no order"
	case o.Relation == "older":
		o.Refused = "the image is older than the running one"
	case o.Relation == "different":
		o.Refused = "the image is not newer than the running one"
	}
	return o
}
