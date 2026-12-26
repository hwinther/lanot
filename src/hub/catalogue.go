package main

import (
	"bytes"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"errors"
	"fmt"
	"io"
	"io/fs"
	"log"
	"net/http"
	"os"
	"path"
	"slices"
	"strings"
	"sync"
	"time"
)

const (
	firmwarePath    = "/firmware/"
	imageSuffix     = ".ota.bin"
	maxImage        = 4 << 20  // all of the flash of a device
	maxCatalogue    = 32 << 20 // it is kept in memory. About 25 images
	maxEntries      = 512      // files and folders that are looked at
	lookEvery       = 10 * time.Second
	transfersAtOnce = 32
	// More than the 15 minutes after which a device gives up
	transferTimeout = 16 * time.Minute
)

type firmwareConfig struct {
	// Directory has images that someone put there, as <device>/<chip>/<board>.ota.bin.
	Directory string `json:"directory"`
	// Releases is another place that images come from. Without either there is no catalogue.
	Releases releasesConfig `json:"releases"`
	// Listen is the TCP address where devices fetch them, without a login. Not the one of the page.
	Listen string `json:"listen"`
	// PublicKeys are the ones the devices have. With any, the hub only offers images that are signed with one of them.
	PublicKeys []string `json:"publicKeys"`

	keys []publicKey
}

func (c *firmwareConfig) enabled() bool { return c.Directory != "" || c.Releases.enabled() }

func (c *firmwareConfig) validate(page string) error {
	if !c.enabled() {
		if c.Listen != "" || len(c.PublicKeys) > 0 {
			return errors.New("directory is missing, and so is releases")
		}
		return c.Releases.validate(c)
	}
	if c.Listen == "" {
		c.Listen = ":8081"
	}
	if c.Listen == page {
		return errors.New("listen has to be another address than the one of the page, which needs a login in front")
	}
	c.keys = nil
	for i, text := range c.PublicKeys {
		key, err := parsePublicKey(text)
		if err != nil {
			return fmt.Errorf("publicKeys[%d]: %w", i, err)
		}
		c.keys = append(c.keys, key)
	}
	return c.Releases.validate(c)
}

// stored is an image in the catalogue. The file is in memory, so what is sent is what was checked, whatever happens to
// the file on disk meanwhile.
type stored struct {
	image
	data   []byte
	etag   string
	source string
	info   fs.FileInfo // of the file when it was read
	err    error       // why it is not in the catalogue
}

// problem is a file that is not in the catalogue.
type problem struct {
	Source string `json:"source"`
	File   string `json:"file"`
	Reason string `json:"reason"`
}

// Where an image is from
const (
	fromDirectory = "directory"
	fromRelease   = "release"
)

// folder is a directory with images.
type folder struct {
	path     string
	source   string
	files    map[string]*stored // by the path in the directory, those with a problem too
	images   map[string]*stored // by slot
	problems []problem
}

// catalogue has the images that devices can be updated to. It looks at its folders when it is asked, but not more often than
// every 10 seconds.
type catalogue struct {
	keys     []publicKey
	places   chan struct{}
	releases *releases // nil when it is off

	mu       sync.Mutex
	looked   time.Time
	folders  []*folder          // an image in the first goes before one for the same devices in the second
	images   map[string]*stored // of all folders, by slot
	problems []problem
}

func newCatalogue(cfg firmwareConfig) *catalogue {
	c := &catalogue{keys: cfg.keys, places: make(chan struct{}, transfersAtOnce)}
	if cfg.Directory != "" {
		c.folders = append(c.folders, &folder{path: cfg.Directory, source: fromDirectory})
	}
	if cfg.Releases.enabled() {
		cache := &folder{path: cfg.Releases.Cache, source: fromRelease}
		c.folders = append(c.folders, cache)
		c.releases = newReleases(cfg.Releases, c, cache)
	}
	return c
}

func (c *catalogue) now() (map[string]*stored, []problem) {
	c.mu.Lock()
	defer c.mu.Unlock()
	if c.looked.IsZero() || time.Since(c.looked) >= lookEvery {
		c.look()
	}
	return c.images, c.problems
}

// look needs the lock.
func (c *catalogue) look() {
	images, problems, total := map[string]*stored{}, []problem{}, 0
	for _, f := range c.folders {
		total = f.look(c.keys, total)
		problems = append(problems, f.problems...)
		for slot, img := range f.images {
			if images[slot] == nil {
				images[slot] = img
			}
		}
	}
	for slot, img := range images {
		if old := c.images[slot]; old == nil || old.etag != img.etag {
			log.Printf("firmware: %s %s, signature: %s, source: %s", slot, img.Version, img.Signature, img.source)
		}
	}
	c.images, c.problems, c.looked = images, problems, time.Now()
}

// look reads what is new or changed. Files that cannot be used are left out and listed as problems. total is how many bytes the
// catalogue has already, and the result how many it has then.
func (c *folder) look(keys []publicKey, total int) int {
	files, images := map[string]*stored{}, map[string]*stored{}
	problems := []problem{}
	report := func(name, reason string) { problems = append(problems, problem{c.source, name, reason}) }

	root, err := os.OpenRoot(c.path)
	if errors.Is(err, fs.ErrNotExist) {
		// Nothing has been put there yet
	} else if err != nil {
		report("", "cannot read the directory of the catalogue")
	} else {
		defer root.Close()
		entries := 0
		_ = fs.WalkDir(root.FS(), ".", func(name string, entry fs.DirEntry, err error) error {
			if name == "." {
				if err != nil {
					report("", "cannot read the directory of the catalogue")
				}
				return nil
			}
			if entries++; entries > maxEntries {
				report("", "too many files, the rest was not looked at")
				return fs.SkipAll
			}
			depth := strings.Count(name, "/")
			if entry.IsDir() {
				// lost+found of a new volume, and folders of tools, are nobody's mistake
				if err != nil || depth > 1 || strings.HasPrefix(entry.Name(), ".") || entry.Name() == "lost+found" {
					return fs.SkipDir
				}
				return nil
			}
			if err != nil || strings.HasPrefix(entry.Name(), ".") {
				return nil
			}
			// Links are not followed, not even inside of the directory
			slot, ok := strings.CutSuffix(name, imageSuffix)
			if !entry.Type().IsRegular() || depth != 2 || !ok {
				report(name, "not a file <device>/<chip>/<board>"+imageSuffix)
				return nil
			}
			file := c.read(root, name, keys)
			if file.err == nil && file.slot() != slot {
				file.err = fmt.Errorf("the name is wrong, this is %s%s", file.slot(), imageSuffix)
			}
			if file.err == nil && total+len(file.data) > maxCatalogue {
				report(name, "the catalogue is full")
				return nil // and not in `files`, to be read again when there is place
			}
			if file.err != nil {
				file.data = nil
				report(name, file.err.Error())
			} else {
				total += len(file.data)
				images[slot] = file
			}
			files[name] = file
			return nil
		})
	}
	for _, p := range problems {
		if !slices.Contains(c.problems, p) {
			log.Printf("firmware: %q is not in the catalogue: %s", p.File, p.Reason)
		}
	}
	c.files, c.images, c.problems = files, images, problems
	return total
}

func (c *folder) read(root *os.Root, name string, keys []publicKey) *stored {
	unreadable := &stored{err: errors.New("cannot read it")}
	f, err := root.Open(name)
	if err != nil {
		return unreadable
	}
	defer f.Close()
	info, err := f.Stat()
	if err != nil || !info.Mode().IsRegular() {
		return unreadable
	}
	if old := c.files[name]; old != nil && old.info != nil && os.SameFile(old.info, info) &&
		old.info.Size() == info.Size() && old.info.ModTime().Equal(info.ModTime()) {
		return old
	}
	if info.Size() > maxImage {
		return &stored{info: info, err: errTooLarge}
	}
	data := make([]byte, info.Size())
	if _, err := io.ReadFull(f, data); err != nil {
		return unreadable
	}
	img, err := parseImage(data, keys)
	return &stored{image: img, data: data, etag: `"` + digestOf(data) + `"`, source: c.source, info: info, err: err}
}

var errTooLarge = fmt.Errorf("larger than %d MiB", maxImage>>20)

func (c *folder) get(slot string, keys []publicKey) *stored {
	root, err := os.OpenRoot(c.path)
	if err != nil {
		return &stored{err: err}
	}
	defer root.Close()
	return c.read(root, slot+imageSuffix, keys)
}

func digestOf(data []byte) string {
	digest := sha256.Sum256(data)
	return hex.EncodeToString(digest[:])
}

// offerFor returns nil if there is nothing for this device, or if the hub does not know what it is.
func (c *catalogue) offerFor(seen identity) *offer {
	words := strings.Fields(seen.uname)
	chip, board := seen.parts()
	if chip == "" {
		return nil
	}
	images, _ := c.now()
	img := images[strings.ToLower(seen.device)+"/"+chip+"/"+board]
	if img == nil {
		return nil
	}
	o := img.offerTo(words[2])
	o.Source = img.source
	return &o
}

// list is for the page. Devices get their images from ServeHTTP, which lists nothing.
func (c *catalogue) list(w http.ResponseWriter, _ *http.Request) {
	type item struct {
		image
		Source string `json:"source"`
		Size   int    `json:"size"`
		Path   string `json:"path"`
	}
	images, problems := c.now()
	items := []item{}
	for slot, img := range images {
		items = append(items, item{img.image, img.source, len(img.data), firmwarePath + slot + imageSuffix})
	}
	slices.SortFunc(items, func(a, b item) int { return strings.Compare(a.Path, b.Path) })
	answer := map[string]any{"images": items, "problems": problems}
	if c.releases != nil {
		state := c.releases.now()
		answer["problems"] = append(slices.Clone(problems), state.problems...)
		answer["releases"] = state
	}
	sendJSON(w, answer)
}

// ServeHTTP is what devices fetch their images from, and the only thing on its address. There is no login in front of
// it, and any host name will do. An address is looked up among the images, so there is no path on disk to get wrong.
func (c *catalogue) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	h := w.Header()
	h.Set("X-Content-Type-Options", "nosniff")
	if r.Method != http.MethodGet && r.Method != http.MethodHead {
		h.Set("Allow", "GET, HEAD")
		http.Error(w, "method not allowed", http.StatusMethodNotAllowed)
		return
	}
	var img *stored
	if name, ok := strings.CutPrefix(r.URL.Path, firmwarePath); ok {
		if slot, ok := strings.CutSuffix(name, imageSuffix); ok {
			images, _ := c.now()
			img = images[slot]
		}
	}
	if img == nil {
		http.Error(w, "not found", http.StatusNotFound)
		return
	}
	select {
	case c.places <- struct{}{}:
		defer func() { <-c.places }()
	default:
		h.Set("Retry-After", "60")
		http.Error(w, "too many transfers", http.StatusServiceUnavailable)
		return
	}
	// An answer in several parts is no use to a device, and one header can ask for thousands of them
	if strings.Contains(r.Header.Get("Range"), ",") {
		r.Header.Del("Range")
	}
	h.Set("Content-Type", "application/octet-stream")
	h.Set("Cache-Control", "no-cache")
	h.Set("ETag", img.etag)
	http.ServeContent(w, r, "", time.Time{}, bytes.NewReader(img.data))
}

func newFirmwareServer(cfg firmwareConfig, handler http.Handler) *http.Server {
	return &http.Server{
		Addr:              cfg.Listen,
		Handler:           handler,
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       15 * time.Second,
		WriteTimeout:      transferTimeout,
		IdleTimeout:       15 * time.Second,
		MaxHeaderBytes:    8 << 10,
	}
}

// addFirmware puts an image in the directory, in the place that it is for, and replaces the one there. The hub notices
// within 10 seconds. It is a command and not a request: the page cannot do this.
func addFirmware(cfg firmwareConfig, in io.Reader) (string, error) {
	if cfg.Directory == "" {
		return "", errors.New("firmware.directory is not set")
	}
	data, err := io.ReadAll(io.LimitReader(in, maxImage+1))
	if err != nil {
		return "", err
	}
	if len(data) > maxImage {
		return "", errTooLarge
	}
	img, err := parseImage(data, cfg.keys)
	if err != nil {
		return "", err
	}
	if err := writeImage(cfg.Directory, img.slot()+imageSuffix, data); err != nil {
		return "", err
	}
	return fmt.Sprintf("%s %s, signature: %s", img.slot(), img.Version, img.Signature), nil
}

// writeImage replaces the file in one step, so that nobody ever sees half of it.
func writeImage(directory, name string, data []byte) error {
	if err := os.MkdirAll(directory, 0o750); err != nil {
		return err
	}
	root, err := os.OpenRoot(directory)
	if err != nil {
		return err
	}
	defer root.Close()
	folder := path.Dir(name)
	if err := root.MkdirAll(folder, 0o750); err != nil {
		return err
	}
	temporary := folder + "/.new-" + rand.Text()
	f, err := root.OpenFile(temporary, os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0o640)
	if err != nil {
		return err
	}
	defer func() { _ = root.Remove(temporary) }() // fails after the rename, as it should
	_, err = f.Write(data)
	if err := errors.Join(err, f.Sync(), f.Close()); err != nil {
		return err
	}
	return root.Rename(temporary, name)
}

// removeFirmware takes an image out, by the name that addFirmware printed.
func removeFirmware(cfg firmwareConfig, slot string) error {
	if cfg.Directory == "" {
		return errors.New("firmware.directory is not set")
	}
	root, err := os.OpenRoot(cfg.Directory)
	if err != nil {
		return err
	}
	defer root.Close()
	return root.Remove(slot + imageSuffix)
}
