package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"math/rand/v2"
	"net/http"
	"path/filepath"
	"regexp"
	"slices"
	"strconv"
	"strings"
	"sync"
	"time"
)

const (
	defaultReleaseInterval = 6 * time.Hour
	minReleaseInterval     = 15 * time.Minute // GitHub allows 60 requests an hour without a login, for all behind one address
	releaseRetry           = 5 * time.Minute  // doubled with each failure, up to the interval
	maxReleaseWait         = 24 * time.Hour
	listTimeout            = 30 * time.Second
	downloadTimeout        = 5 * time.Minute
	maxReleaseList         = 8 << 20
	maxReleaseFiles        = 64 // in one release
	releasesPerPage        = 100
)

var (
	validRepository = regexp.MustCompile(`^[A-Za-z0-9][A-Za-z0-9-]{0,38}/[A-Za-z0-9_-][A-Za-z0-9._-]{0,99}$`)
	// The firmware has these tags. The hub has hub-v1.2.3, and v1.2.3-something was never one that a device can order.
	firmwareTag    = regexp.MustCompile(`^v\d{1,9}\.\d{1,9}\.\d{1,9}$`)
	validAssetName = regexp.MustCompile(`^[A-Za-z0-9_-][A-Za-z0-9._-]{0,150}\.ota\.bin$`)
)

type releasesConfig struct {
	// Repository on GitHub, as owner/name. Empty turns this off. No request can change it.
	Repository string `json:"repository"`
	// Cache is a directory for the images, which the hub writes to. Not the one that people put images in.
	Cache string `json:"cache"`
	// Interval between two checks, such as "6h".
	Interval string `json:"interval"`

	interval time.Duration
}

func (c *releasesConfig) enabled() bool { return c.Repository != "" }

func (c *releasesConfig) validate(all *firmwareConfig) error {
	if !c.enabled() {
		if c.Cache != "" || c.Interval != "" {
			return errors.New("releases: repository is missing")
		}
		return nil
	}
	if !validRepository.MatchString(c.Repository) {
		return fmt.Errorf("releases: repository %q is not owner/name", c.Repository)
	}
	if len(all.keys) == 0 {
		// Whoever can make a release could otherwise install anything on a device that does not check signatures itself
		return errors.New("releases: publicKeys is missing, and nothing from GitHub is used without a signature")
	}
	if c.Cache == "" {
		return errors.New("releases: cache is missing")
	}
	if inside(c.Cache, all.Directory) || inside(all.Directory, c.Cache) {
		return errors.New("releases: cache and directory have to be apart")
	}
	c.interval = defaultReleaseInterval
	if c.Interval != "" {
		interval, err := time.ParseDuration(c.Interval)
		if err != nil || interval < minReleaseInterval {
			return fmt.Errorf("releases: interval has to be a time of at least %v, such as 6h", minReleaseInterval)
		}
		c.interval = interval
	}
	return nil
}

func inside(folder, other string) bool {
	if folder == "" || other == "" {
		return false
	}
	relative, err := filepath.Rel(other, folder)
	return err == nil && relative != ".." && !strings.HasPrefix(relative, "../")
}

// releases fills a folder with the images of the newest firmware release on GitHub. What is in the folder stays in use when
// GitHub does not answer.
type releases struct {
	cfg       releasesConfig
	catalogue *catalogue
	cache     *folder // protected by the lock of the catalogue

	http *http.Client
	// Where to ask, and the only host that a download may be redirected to. Not configurable, only changed by tests.
	api, downloads, storage string

	etag    string            // of the list. Kept until everything in it was dealt with
	refused map[string]string // why files that were downloaded are of no use, by digest or else id

	mu    sync.Mutex
	state releasesState
}

// releasesState is what the API says about the last check.
type releasesState struct {
	Repository string    `json:"repository"`
	Release    string    `json:"release,omitempty"` // the newest with images
	Checked    time.Time `json:"checked,omitzero"`  // the last time GitHub answered
	Error      string    `json:"error,omitempty"`   // why the last check failed
	problems   []problem
}

func newReleases(cfg releasesConfig, c *catalogue, cache *folder) *releases {
	r := &releases{
		cfg: cfg, catalogue: c, cache: cache, refused: map[string]string{}, state: releasesState{Repository: cfg.Repository},
		api: "https://api.github.com", downloads: "https://github.com", storage: "release-assets.githubusercontent.com",
	}
	r.http = &http.Client{
		Transport: &http.Transport{
			Proxy: nil, TLSHandshakeTimeout: 10 * time.Second, ResponseHeaderTimeout: 20 * time.Second,
			MaxResponseHeaderBytes: 64 << 10, IdleConnTimeout: time.Minute, ForceAttemptHTTP2: true,
		},
		CheckRedirect: func(req *http.Request, via []*http.Request) error {
			// The list is never redirected, except for a repository with a new name, which belongs in the configuration
			if len(via) > 1 || req.URL.Scheme != "https" || req.URL.Host != r.storage || !strings.HasPrefix(via[0].URL.String(), r.downloads+"/") {
				return fmt.Errorf("redirected to %q, which is not followed", req.URL.Host)
			}
			return nil
		},
	}
	return r
}

func (r *releases) now() releasesState {
	r.mu.Lock()
	defer r.mu.Unlock()
	return r.state
}

func (r *releases) run(ctx context.Context) {
	log.Printf("firmware: releases of %s, every %v", r.cfg.Repository, r.cfg.interval)
	for failures := 0; ; {
		err := r.check(ctx)
		if ctx.Err() != nil {
			return
		}
		if err == nil {
			failures = 0
		} else {
			failures++
			log.Printf("firmware: releases of %s: %v", r.cfg.Repository, err)
		}
		select {
		case <-ctx.Done():
			return
		case <-time.After(r.wait(failures, err)):
		}
	}
}

// wait is how long until the next check, with up to 10% more so that hubs do not all come at once.
func (r *releases) wait(failures int, err error) time.Duration {
	wait := r.cfg.interval
	if failures > 0 {
		wait = min(wait, releaseRetry<<min(failures-1, 10))
	}
	if limited := (*limitError)(nil); errors.As(err, &limited) {
		wait = max(wait, min(limited.wait, maxReleaseWait))
	}
	return wait + rand.N(wait/10)
}

type limitError struct{ wait time.Duration }

func (e *limitError) Error() string {
	return fmt.Sprintf("GitHub wants no more requests for %v", e.wait.Round(time.Second))
}

type release struct {
	Tag        string `json:"tag_name"`
	Draft      bool
	Prerelease bool
	Assets     []asset
}

type asset struct {
	ID     int64
	Name   string
	State  string
	Size   int64
	Digest string // "sha256:...", or empty
}

func (r *releases) check(ctx context.Context) error {
	all, etag, err := r.list(ctx)
	if err != nil {
		r.note(func(s *releasesState) { s.Error = err.Error() })
		return err
	}
	if all == nil { // as last time
		r.note(func(s *releasesState) { s.Checked, s.Error = time.Now().UTC().Truncate(time.Second), "" })
		return nil
	}
	newest, files := newestWithImages(all)
	problems := []problem{}
	report := func(name, reason string) {
		problems = append(problems, problem{fromRelease, newest + "/" + name, reason})
		log.Printf("firmware: %s of %s is not used: %s", name, newest, reason)
	}
	if len(files) > maxReleaseFiles {
		files = files[:maxReleaseFiles]
		report("", "too many files, the rest was not looked at")
	}
	err = nil
	for _, a := range files {
		reason, failed := r.take(ctx, newest, a)
		if failed != nil { // comes again at the next check
			err = errors.Join(err, fmt.Errorf("%s: %w", a.Name, failed))
			if ctx.Err() != nil {
				return err
			}
		} else if reason != "" {
			report(a.Name, reason)
		}
	}
	if err == nil {
		r.etag = etag
	}
	r.note(func(s *releasesState) {
		s.Release, s.Checked, s.Error, s.problems = newest, time.Now().UTC().Truncate(time.Second), "", problems
		if err != nil {
			s.Error = err.Error()
		}
	})
	return err
}

func (r *releases) note(change func(*releasesState)) {
	r.mu.Lock()
	defer r.mu.Unlock()
	change(&r.state)
}

// newestWithImages looks at firmware releases only: no drafts, no prereleases, and none of the hub.
func newestWithImages(all []release) (tag string, files []asset) {
	var newest [4]int
	for _, one := range all {
		version, ok := parseRelease(one.Tag)
		if one.Draft || one.Prerelease || !firmwareTag.MatchString(one.Tag) || !ok || (tag != "" && slices.Compare(version[:], newest[:]) <= 0) {
			continue
		}
		images := slices.DeleteFunc(slices.Clone(one.Assets), func(a asset) bool { return !validAssetName.MatchString(a.Name) || a.State != "uploaded" })
		if len(images) > 0 {
			tag, newest, files = one.Tag, version, images
		}
	}
	return tag, files
}

// list returns nil if nothing has changed since the last list that was dealt with.
func (r *releases) list(ctx context.Context) ([]release, string, error) {
	ctx, cancel := context.WithTimeout(ctx, listTimeout)
	defer cancel()
	address := r.api + "/repos/" + r.cfg.Repository + "/releases?per_page=" + strconv.Itoa(releasesPerPage)
	resp, err := r.get(ctx, address, map[string]string{
		"Accept": "application/vnd.github+json", "X-GitHub-Api-Version": "2022-11-28", "If-None-Match": r.etag,
	})
	if err != nil {
		return nil, "", err
	}
	defer resp.Body.Close()
	switch resp.StatusCode {
	case http.StatusOK:
	case http.StatusNotModified:
		return nil, "", nil
	case http.StatusForbidden, http.StatusTooManyRequests:
		return nil, "", &limitError{limitOf(resp.Header)}
	default:
		return nil, "", fmt.Errorf("GitHub answered with status %d", resp.StatusCode)
	}
	body, err := io.ReadAll(io.LimitReader(resp.Body, maxReleaseList+1))
	if err != nil {
		return nil, "", plain(err)
	}
	all := []release{}
	if len(body) > maxReleaseList || json.Unmarshal(body, &all) != nil || all == nil {
		return nil, "", errors.New("GitHub sent a list that the hub does not understand")
	}
	return all, resp.Header.Get("ETag"), nil
}

func limitOf(h http.Header) time.Duration {
	wait := time.Hour
	if seconds, err := strconv.Atoi(h.Get("Retry-After")); err == nil {
		wait = time.Duration(min(max(seconds, 0), 1<<20)) * time.Second
	} else if at, err := strconv.ParseInt(h.Get("X-RateLimit-Reset"), 10, 64); err == nil && h.Get("X-RateLimit-Remaining") == "0" {
		wait = time.Until(time.Unix(at, 0))
	}
	return max(wait, time.Minute)
}

func (r *releases) get(ctx context.Context, address string, headers map[string]string) (*http.Response, error) {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, address, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", "lanot-hub")
	for name, value := range headers {
		if value != "" {
			req.Header.Set(name, value)
		}
	}
	resp, err := r.http.Do(req)
	return resp, plain(err)
}

// plain takes the address out of an error of net/http. It is long, and signed, when it is the one of a download.
func plain(err error) error {
	var wrapped interface {
		error
		Unwrap() error
		Timeout() bool
	}
	if errors.As(err, &wrapped) && wrapped.Unwrap() != nil && strings.Contains(err.Error(), "://") {
		return fmt.Errorf("cannot reach GitHub: %w", wrapped.Unwrap())
	}
	return err
}

// take downloads a file, unless the hub has it, and puts it in the cache if it is newer than what is there. reason is why
// it is of no use, and err why it could not be told.
func (r *releases) take(ctx context.Context, tag string, a asset) (reason string, err error) {
	digest, hasDigest := strings.CutPrefix(a.Digest, "sha256:")
	key := digest
	if !hasDigest {
		key = strconv.FormatInt(a.ID, 10)
	}
	if a.Size <= 0 || a.Size > maxImage {
		return errTooLarge.Error(), nil
	}
	if reason := r.refused[key]; reason != "" {
		return reason, nil
	}
	if hasDigest && r.has(digest) {
		return "", nil
	}
	data, err := r.download(ctx, tag, a)
	if err != nil {
		return "", err
	}
	if hasDigest && digestOf(data) != digest {
		return "", errors.New("the download is not what GitHub announced")
	}
	img, err := parseImage(data, r.catalogue.keys)
	if err != nil {
		r.refused[key] = err.Error()
		return err.Error(), nil
	}
	reason, err = r.store(img, data)
	if reason != "" {
		r.refused[key] = reason
	}
	return reason, err
}

// has tells whether the cache has a file.
func (r *releases) has(digest string) bool {
	r.catalogue.mu.Lock()
	defer r.catalogue.mu.Unlock()
	r.catalogue.look()
	for _, img := range r.cache.images {
		if img.etag == `"`+digest+`"` {
			return true
		}
	}
	return false
}

func (r *releases) store(img image, data []byte) (reason string, err error) {
	r.catalogue.mu.Lock()
	defer r.catalogue.mu.Unlock()
	// From the disk, because one that did not fit in memory still counts
	if have := r.cache.get(img.slot(), r.catalogue.keys); have.err == nil {
		if have.etag == `"`+digestOf(data)+`"` {
			return "", nil
		}
		if relation := img.offerTo(have.Version).Relation; relation != "newer" {
			return fmt.Sprintf("%s is %s, and the hub has %s already", img.slot(), img.Version, have.Version), nil
		}
	}
	if err := writeImage(r.cfg.Cache, img.slot()+imageSuffix, data); err != nil {
		return "", err
	}
	r.catalogue.look()
	return "", nil
}

// download builds the address itself, from checked parts, and does not use the ones in the list.
func (r *releases) download(ctx context.Context, tag string, a asset) ([]byte, error) {
	ctx, cancel := context.WithTimeout(ctx, downloadTimeout)
	defer cancel()
	resp, err := r.get(ctx, r.downloads+"/"+r.cfg.Repository+"/releases/download/"+tag+"/"+a.Name, nil)
	if err != nil {
		return nil, err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("GitHub answered with status %d", resp.StatusCode)
	}
	data, err := io.ReadAll(io.LimitReader(resp.Body, a.Size+1))
	if err != nil {
		return nil, plain(err)
	}
	if int64(len(data)) != a.Size {
		return nil, errors.New("the download has another size than GitHub announced")
	}
	return data, nil
}
