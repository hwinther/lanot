package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

// fakeGitHub answers like the API and the downloads of GitHub. The files are on a second host, as there.
type fakeGitHub struct {
	web, storage *httptest.Server
	releases     []map[string]any
	files        map[string][]byte // by <tag>/<name>
	list         http.HandlerFunc  // instead of the list, if not nil
	send         http.HandlerFunc  // instead of the files, if not nil
	redirect     string            // to another place than the storage, if not empty
	lists, sent  int
	agents       string
}

func newGitHub(t *testing.T) *fakeGitHub {
	t.Helper()
	g := &fakeGitHub{files: map[string][]byte{}}
	g.storage = httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		g.sent++
		if g.send != nil {
			g.send(w, r)
			return
		}
		_, _ = w.Write(g.files[strings.TrimPrefix(r.URL.Path, "/")])
	}))
	g.web = httptest.NewTLSServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		g.agents = r.UserAgent()
		if name, ok := strings.CutPrefix(r.URL.Path, "/someone/firmware/releases/download/"); ok {
			target := g.storage.URL + "/" + name + "?signed=secret"
			if g.redirect != "" {
				target = g.redirect
			}
			http.Redirect(w, r, target, http.StatusFound)
			return
		}
		if r.URL.String() != "/repos/someone/firmware/releases?per_page=100" {
			http.NotFound(w, r)
			return
		}
		g.lists++
		if g.list != nil {
			g.list(w, r)
			return
		}
		body, _ := json.Marshal(g.releases)
		etag := `W/"` + digestOf(body) + `"`
		w.Header().Set("ETag", etag)
		if r.Header.Get("If-None-Match") == etag {
			w.WriteHeader(http.StatusNotModified)
			return
		}
		_, _ = w.Write(body)
	}))
	t.Cleanup(g.web.Close)
	t.Cleanup(g.storage.Close)
	return g
}

// publish adds a release with fixtures: the name of each file, and what is in it.
func (g *fakeGitHub) publish(t *testing.T, tag string, files map[string]string, more ...string) {
	t.Helper()
	assets := []map[string]any{}
	for name, from := range files {
		data := fixture(t, from)
		g.files[tag+"/"+name] = data
		assets = append(assets, map[string]any{
			"id": len(g.files), "name": name, "state": "uploaded", "size": len(data), "digest": "sha256:" + digestOf(data),
			"browser_download_url": "https://192.0.2.99/evil", "url": "https://192.0.2.99/evil",
		})
	}
	one := map[string]any{"tag_name": tag, "draft": false, "prerelease": false, "assets": assets}
	for _, flag := range more {
		one[flag] = true
	}
	g.releases = append(g.releases, one)
}

func (g *fakeGitHub) catalogue(t *testing.T, folder string) *catalogue {
	t.Helper()
	cfg := firmwareConfig{
		Directory: filepath.Join(folder, "own"), Releases: releasesConfig{Repository: "someone/firmware", Cache: filepath.Join(folder, "cache")},
		PublicKeys: []string{string(fixture(t, "one.hex"))},
	}
	if err := cfg.validate(":8080"); err != nil {
		t.Fatal(err)
	}
	c := newCatalogue(cfg)
	r := c.releases
	r.api, r.downloads, r.storage = g.web.URL, g.web.URL, g.storage.Listener.Addr().String()
	// Both servers have the same certificate
	r.http.Transport.(*http.Transport).TLSClientConfig = g.web.Client().Transport.(*http.Transport).TLSClientConfig
	return c
}

// has is what the catalogue has, as "<slot> <version> <source>".
func has(c *catalogue) string {
	lookAgain(c)
	images, _ := c.now()
	var all []string
	for _, chip := range allChips {
		slot := "nodetest/" + chip + "/board-" + chip
		if img := images[slot]; img != nil {
			all = append(all, chip+" "+img.Version+" "+img.source)
		}
	}
	return strings.Join(all, ", ")
}

func checkReleases(t *testing.T, c *catalogue, problem string) {
	t.Helper()
	err := c.releases.check(t.Context())
	if problem == "" && err != nil || problem != "" && (err == nil || !strings.Contains(err.Error(), problem)) {
		t.Errorf("%v, want %q", err, problem)
	}
	if err != nil && (strings.Contains(err.Error(), "signed=") || c.releases.now().Error != err.Error()) {
		t.Errorf("%v, and the API says %q", err, c.releases.now().Error)
	}
}

func TestReleases(t *testing.T) {
	g, folder := newGitHub(t), t.TempDir()
	g.publish(t, "hub-v9.0.0", map[string]string{"a.ota.bin": "esp32c6.signed"})
	g.publish(t, "v1.2.0", map[string]string{"esp32.ota.bin": "esp32.older", "c6.ota.bin": "esp32c6.older"})
	g.publish(t, "v1.3.0", map[string]string{"lanot-nodetest-board-esp32.ota.bin": "esp32.signed", "esp8266.ota.bin": "esp8266.signed", "mcuimg.bin": "bad.chip"})
	g.publish(t, "v1.4.0", nil) // without images, as all there are today
	g.publish(t, "v2.0.0", map[string]string{"a.ota.bin": "esp32s31.signed"}, "prerelease")
	g.publish(t, "v2.1.0", map[string]string{"a.ota.bin": "esp32s31.signed"}, "draft")
	g.publish(t, "v2.2.0-fix0", map[string]string{"a.ota.bin": "esp32s31.signed"})
	g.publish(t, "v2.3.0/../../x", map[string]string{"a.ota.bin": "esp32s31.signed"})
	c := g.catalogue(t, folder)
	if got := has(c); got != "" {
		t.Error(got)
	}
	checkReleases(t, c, "")
	const want = "esp32 v1.3.0 release, esp8266 v1.3.0 release"
	if got := has(c); got != want || g.agents != "lanot-hub" {
		t.Error(got)
	}
	if s := c.releases.now(); s.Release != "v1.3.0" || s.Error != "" || time.Since(s.Checked) > time.Minute || len(s.problems) != 0 {
		t.Errorf("%+v", s)
	}
	rec := do(c, "GET", espPath, "")
	if rec.Code != 200 || !bytes.Equal(rec.Body.Bytes(), fixture(t, "esp8266.signed")) {
		t.Errorf("%d", rec.Code)
	}
	// Nothing new: one request, and no download
	checkReleases(t, c, "")
	if g.lists != 2 || g.sent != 2 {
		t.Errorf("%d lists, %d downloads", g.lists, g.sent)
	}
	// Nor after a restart, or when only the text of a release changes
	c = g.catalogue(t, folder)
	checkReleases(t, c, "")
	g.releases[0]["body"] = "new"
	checkReleases(t, c, "")
	if got := has(c); got != want || g.sent != 2 {
		t.Errorf("%s, %d downloads", got, g.sent)
	}
	// GitHub is gone: what there is stays, also after a restart
	g.web.Close()
	checkReleases(t, c, "cannot reach GitHub")
	c = g.catalogue(t, folder)
	checkReleases(t, c, "cannot reach GitHub")
	if got := has(c); got != want {
		t.Error(got)
	}
	// What a person puts in the directory goes first, also when it is older
	put(t, folder, "own/nodetest/esp32/board-esp32.ota.bin", fixture(t, "esp32.older"))
	if got := has(c); got != "esp32 v1.2.0-7-gabcdef0 directory, esp8266 v1.3.0 release" {
		t.Error(got)
	}
}

// A release as release.yml and release.py make it: every signed image is taken, for its board, and nothing else.
func TestReleaseOfTheFirmware(t *testing.T) {
	g := newGitHub(t)
	folder := os.Getenv("LANOT_TEST_IMAGES")
	images := strings.Split(strings.TrimSpace(string(fixture(t, "release.txt"))), "\n")
	entries, err := os.ReadDir(filepath.Join(folder, "release"))
	if err != nil || len(images) < 11 || len(entries) != 2*len(images)+2 {
		t.Fatalf("%v, %d images, %d files", err, len(images), len(entries))
	}
	files := map[string]string{}
	for _, entry := range entries {
		files[entry.Name()] = "release/" + entry.Name()
	}
	g.publish(t, "v1.3.0", files)
	g.publish(t, "v1.4.0", files, "draft") // the next one, which nobody has published
	c := g.catalogue(t, t.TempDir())
	checkReleases(t, c, "")
	lookAgain(c)
	found, problems := c.now()
	if len(found) != len(images) || len(problems) != 0 || g.sent != len(images) || c.releases.now().Release != "v1.3.0" {
		t.Errorf("%d images, %v, %d downloads, %+v", len(found), problems, g.sent, c.releases.now())
	}
	for _, image := range images {
		slot := strings.ReplaceAll(image, " ", "/")
		if img := found[slot]; img == nil || img.Version != "v1.3.0" || img.source != "release" {
			t.Errorf("%s: %+v", slot, img)
		}
		rec := do(c, "GET", "/firmware/"+slot+".ota.bin", "")
		want := fixture(t, "release/lanot-"+strings.ReplaceAll(image, " ", "-")+".ota.bin")
		if rec.Code != 200 || !bytes.Equal(rec.Body.Bytes(), want) {
			t.Errorf("%s: %d", slot, rec.Code)
		}
	}
}

func TestReleasesNeverGoBack(t *testing.T) {
	g, folder := newGitHub(t), t.TempDir()
	g.publish(t, "v1.2.0", map[string]string{"a.ota.bin": "esp32.older"})
	c := g.catalogue(t, folder)
	checkReleases(t, c, "")
	g.publish(t, "v1.3.0", map[string]string{"a.ota.bin": "esp32.signed"})
	checkReleases(t, c, "")
	if got := has(c); got != "esp32 v1.3.0 release" {
		t.Error(got)
	}
	// An old image under a new tag, and an old release after the new one is gone
	g.publish(t, "v1.4.0", map[string]string{"a.ota.bin": "esp32.older"})
	for range 2 {
		checkReleases(t, c, "")
		if s := c.releases.now(); len(s.problems) != 1 || s.problems[0].File != "v1.4.0/a.ota.bin" ||
			s.problems[0].Reason != "nodetest/esp32/board-esp32 is v1.2.0-7-gabcdef0, and the hub has v1.3.0 already" {
			t.Errorf("%+v", s.problems)
		}
		c.releases.etag = ""
	}
	g.releases = g.releases[:1]
	checkReleases(t, c, "")
	if got := has(c); got != "esp32 v1.3.0 release" {
		t.Error(got)
	}
}

// Whoever controls the releases, but has no signing key.
func TestReleasesFromSomeoneElse(t *testing.T) {
	g, folder := newGitHub(t), t.TempDir()
	g.publish(t, "v9.0.0", map[string]string{
		"unsigned.ota.bin": "esp32.unsigned", "other.ota.bin": "esp32c6.other_key", "module.ota.bin": "bad.module", "good.ota.bin": "esp8266.signed",
		"../../x.ota.bin": "esp32.signed", ".hidden.ota.bin": "esp32.signed",
	})
	c := g.catalogue(t, folder)
	checkReleases(t, c, "")
	if got := has(c); got != "esp8266 v1.3.0 release" {
		t.Error(got)
	}
	rec := httptest.NewRecorder()
	c.list(rec, nil)
	for _, want := range []string{
		`{"source":"release","file":"v9.0.0/unsigned.ota.bin","reason":"not signed"}`,
		`{"source":"release","file":"v9.0.0/other.ota.bin","reason":"signed with an unknown key"}`,
		`"releases":{"repository":"someone/firmware","release":"v9.0.0","checked":"`,
	} {
		if !strings.Contains(rec.Body.String(), want) {
			t.Errorf("no %s in %s", want, rec.Body)
		}
	}
	// They are not fetched again
	sent := g.sent
	c.releases.etag = ""
	checkReleases(t, c, "")
	if g.sent != sent {
		t.Errorf("%d downloads more", g.sent-sent)
	}
	files, _ := filepath.Glob(filepath.Join(folder, "cache", "*", "*", "*"))
	if len(files) != 1 {
		t.Errorf("%v", files)
	}
}

func TestReleaseDownloadsThatFail(t *testing.T) {
	good := fixture(t, "esp32.signed")
	changed := bytes.Clone(good)
	changed[1000] ^= 1
	sends := func(data []byte) http.HandlerFunc {
		return func(w http.ResponseWriter, _ *http.Request) { _, _ = w.Write(data) }
	}
	elsewhere := newDevice(t, answer(200, "x"))
	for name, c := range map[string]struct {
		send     http.HandlerFunc
		redirect string
		want     string
	}{
		"half": {send: func(w http.ResponseWriter, _ *http.Request) {
			w.Header().Set("Content-Length", fmt.Sprint(len(good)))
			_, _ = w.Write(good[:len(good)/2])
		}, want: "unexpected EOF"},
		"short":           {send: sends(good[:100]), want: "another size"},
		"endless":         {send: sends(make([]byte, maxImage*2)), want: "another size"},
		"changed":         {send: sends(changed), want: "not what GitHub announced"},
		"error":           {send: answer(500, ""), want: "status 500"},
		"redirect twice":  {send: func(w http.ResponseWriter, r *http.Request) { http.Redirect(w, r, "/again", http.StatusFound) }, want: "not followed"},
		"to another host": {redirect: elsewhere.URL, want: "not followed"},
		"to plain HTTP":   {redirect: "http://storage", want: "not followed"},
		"to the metadata": {redirect: "https://169.254.169.254/latest", want: `redirected to "169.254.169.254"`},
	} {
		t.Run(name, func(t *testing.T) {
			g, folder := newGitHub(t), t.TempDir()
			g.publish(t, "v1.3.0", map[string]string{"a.ota.bin": "esp32.signed"})
			catalogue := g.catalogue(t, folder)
			g.send, g.redirect = c.send, c.redirect
			checkReleases(t, catalogue, c.want)
			if got := has(catalogue); got != "" {
				t.Error(got)
			}
			if _, err := os.Stat(filepath.Join(folder, "cache")); err == nil {
				t.Error("something was written")
			}
			// The next check tries again, although the list is the same
			g.send, g.redirect = nil, ""
			checkReleases(t, catalogue, "")
			if got := has(catalogue); got != "esp32 v1.3.0 release" {
				t.Error(got)
			}
		})
	}
	if elsewhere.asked() != "" {
		t.Error(elsewhere.asked())
	}
}

func TestReleaseListsThatFail(t *testing.T) {
	for name, c := range map[string]struct {
		list http.HandlerFunc
		want string
	}{
		"not JSON": {answer(200, "<html>"), "does not understand"},
		"null":     {answer(200, "null"), "does not understand"},
		"an error": {answer(200, `{"message": "x"}`), "does not understand"},
		"endless":  {func(w http.ResponseWriter, _ *http.Request) { _, _ = io.CopyN(w, zeroReader{}, maxReleaseList*2) }, "does not understand"},
		"missing":  {answer(404, ""), "status 404"},
		"renamed": {func(w http.ResponseWriter, r *http.Request) {
			http.Redirect(w, r, "/repositories/1/releases", http.StatusMovedPermanently)
		}, "not followed"},
		"limited": {func(w http.ResponseWriter, _ *http.Request) {
			w.Header().Set("X-RateLimit-Remaining", "0")
			w.Header().Set("X-RateLimit-Reset", fmt.Sprint(time.Now().Add(40*time.Minute).Unix()))
			w.WriteHeader(http.StatusForbidden)
		}, "no more requests for"},
	} {
		t.Run(name, func(t *testing.T) {
			g := newGitHub(t)
			catalogue := g.catalogue(t, t.TempDir())
			g.list = c.list
			checkReleases(t, catalogue, c.want)
		})
	}
}

type zeroReader struct{}

func (zeroReader) Read(p []byte) (int, error) { return len(p), nil }

func TestReleaseWaits(t *testing.T) {
	r := newReleases(releasesConfig{interval: time.Hour}, nil, nil)
	failed := io.EOF
	for _, c := range []struct {
		failures int
		err      error
		want     time.Duration
	}{
		{0, nil, time.Hour}, {1, failed, 5 * time.Minute}, {2, failed, 10 * time.Minute}, {4, failed, 40 * time.Minute}, {5, failed, time.Hour},
		{1000, failed, time.Hour}, {1, &limitError{40 * time.Minute}, 40 * time.Minute}, {1, &limitError{time.Minute}, 5 * time.Minute},
		{1, &limitError{1000 * time.Hour}, maxReleaseWait},
	} {
		if got := r.wait(c.failures, c.err); got < c.want || got > c.want+c.want/10 {
			t.Errorf("%d %v: %v, want %v", c.failures, c.err, got, c.want)
		}
	}
	for want, headers := range map[time.Duration]map[string]string{
		time.Hour: {}, 90 * time.Second: {"Retry-After": "90"}, time.Minute: {"Retry-After": "-5"},
	} {
		h := http.Header{}
		for name, value := range headers {
			h.Set(name, value)
		}
		if got := limitOf(h); got != want {
			t.Errorf("%v: %v", headers, got)
		}
	}
}

func TestReleasesConfig(t *testing.T) {
	key := string(fixture(t, "one.hex"))
	file := func(releases, more string) string {
		return `{"firmware": {"releases": {` + releases + `}, "publicKeys": ["` + key + `"]` + more + `}}`
	}
	cfg, err := load(t, file(`"repository": "someone/firmware", "cache": "/c"`, ""))
	if err != nil || cfg.Firmware.Releases.interval != 6*time.Hour || cfg.Firmware.Listen != ":8081" {
		t.Errorf("%+v %v", cfg.Firmware, err)
	}
	if _, err := addFirmware(cfg.Firmware, bytes.NewReader(fixture(t, "esp32.signed"))); err == nil {
		t.Error("added without a directory")
	}
	for body, want := range map[string]string{
		`{"firmware": {"releases": {"repository": "someone/firmware", "cache": "/c"}}}`:               "publicKeys",
		`{"firmware": {"directory": "/d", "releases": {"cache": "/c"}}}`:                              "repository",
		file(`"repository": "someone/firmware"`, ""):                                                  "cache",
		file(`"repository": "https://github.com/a/b", "cache": "/c"`, ""):                             "owner/name",
		file(`"repository": "a/../b", "cache": "/c"`, ""):                                             "owner/name",
		file(`"repository": "a/..", "cache": "/c"`, ""):                                               "owner/name",
		file(`"repository": "a/b?x", "cache": "/c"`, ""):                                              "owner/name",
		file(`"repository": "a/b", "cache": "/c", "interval": "1m"`, ""):                              "interval",
		file(`"repository": "a/b", "cache": "/c", "interval": "often"`, ""):                           "interval",
		file(`"repository": "a/b", "cache": "/c"`, `, "directory": "/c"`):                             "apart",
		file(`"repository": "a/b", "cache": "/c/d"`, `, "directory": "/c"`):                           "apart",
		file(`"repository": "a/b", "cache": "/c"`, `, "directory": "/c/d/../e"`):                      "apart",
		file(`"repository": "a/b", "cache": "/c", "api": "https://192.0.2.1"`, `, "directory": "/d"`): "unknown field",
	} {
		if _, err := load(t, body); err == nil || !strings.Contains(err.Error(), want) {
			t.Errorf("%s: %v, want %s", body, err, want)
		}
	}
}
