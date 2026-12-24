package main

import (
	"encoding/json"
	"errors"
	"io"
	"log"
	"mime"
	"net"
	"net/http"
	"slices"
	"strings"

	"github.com/wshno/static-server/staticserver"
)

const maxBody = 4 << 10

// What can be read from a device without a command.
var readable = []string{"schema/v2", "version", "uname", "uptime", "sysinfo"}

type hub struct {
	cfg    config
	source source
	client *deviceClient
}

// newHub returns the handler for everything the hub serves, and a function that closes the files of the web UI.
func newHub(cfg config, devices source) (http.Handler, func(), error) {
	h := &hub{cfg: cfg, source: devices, client: newDeviceClient()}

	files := staticserver.DefaultConfig()
	files.Root = cfg.UI
	files.Headers = map[string]string{
		// The page has the rest of its policy inside, but this part only works as a header. It keeps other sites from
		// showing the page in a frame and having someone click in it.
		"Content-Security-Policy": "frame-ancestors 'none'",
		"X-Content-Type-Options":  "nosniff",
		"Referrer-Policy":         "no-referrer",
	}
	ui, err := staticserver.New(files)
	if err != nil {
		return nil, nil, err
	}

	api := http.NewServeMux()
	api.HandleFunc("GET /hub/v1/devices", h.list)
	api.HandleFunc("GET /hub/v1/devices/{id}/{path...}", h.read)
	api.HandleFunc("POST /hub/v1/devices/{id}/api/{path...}", h.command)
	api.HandleFunc("/", func(w http.ResponseWriter, _ *http.Request) {
		fail(w, &apiError{http.StatusNotFound, "not_found", "The hub has no such address"})
	})

	mux := http.NewServeMux()
	mux.HandleFunc("GET /healthz", func(w http.ResponseWriter, _ *http.Request) {
		_, _ = io.WriteString(w, "ok\n")
	})
	mux.Handle("/hub/", h.guard(api))
	mux.Handle("/", ui)
	return mux, ui.Close, nil
}

// guard keeps other web sites from using the browser of someone who can reach the hub. Its first check is for DNS
// rebinding, where another site's name points to the hub, and the second for ordinary requests from other sites.
// command() adds a third, the content type. None of this is a login.
func (h *hub) guard(next http.Handler) http.Handler {
	crossOrigin := http.NewCrossOriginProtection()
	crossOrigin.SetDenyHandler(http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) {
		fail(w, &apiError{http.StatusForbidden, "cross_origin", "Commands from other web sites are not allowed"})
	}))
	next = crossOrigin.Handler(next)
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if len(h.cfg.AllowedHosts) > 0 && !slices.Contains(h.cfg.AllowedHosts, hostName(r.Host)) {
			fail(w, &apiError{http.StatusForbidden, "wrong_host", "The hub does not go by this name; see allowedHosts"})
			return
		}
		next.ServeHTTP(w, r)
	})
}

func hostName(hostPort string) string {
	host, _, err := net.SplitHostPort(hostPort)
	if err != nil {
		host = hostPort
	}
	return strings.ToLower(strings.Trim(host, "[]"))
}

func (h *hub) find(w http.ResponseWriter, r *http.Request) (device, bool) {
	id := r.PathValue("id")
	for _, d := range h.source.devices() {
		if d.ID == id {
			return d, true
		}
	}
	fail(w, &apiError{http.StatusNotFound, "not_found", "The hub has no such device"})
	return device{}, false
}

func (h *hub) list(w http.ResponseWriter, _ *http.Request) {
	type item struct {
		ID   string `json:"id"`
		Name string `json:"name"`
	}
	items := []item{}
	for _, d := range h.source.devices() {
		items = append(items, item{d.ID, d.Name})
	}
	body, err := json.Marshal(map[string]any{"devices": items})
	if err != nil {
		fail(w, err)
		return
	}
	send(w, http.StatusOK, body)
}

func (h *hub) read(w http.ResponseWriter, r *http.Request) {
	d, ok := h.find(w, r)
	if !ok {
		return
	}
	path := r.PathValue("path")
	if strings.HasPrefix(path, "api/") {
		w.Header().Set("Allow", http.MethodPost)
		fail(w, &apiError{http.StatusMethodNotAllowed, "method_not_allowed", "Commands are sent with POST"})
		return
	}
	if !slices.Contains(readable, path) {
		fail(w, &apiError{http.StatusNotFound, "not_found", "The hub has no such address"})
		return
	}
	h.pass(w, r, d, path, "")
}

func (h *hub) command(w http.ResponseWriter, r *http.Request) {
	d, ok := h.find(w, r)
	if !ok {
		return
	}
	path := "api/" + r.PathValue("path")
	if !validCommand.MatchString(path) {
		fail(w, &apiError{http.StatusNotFound, "not_found", "This is not a command"})
		return
	}
	// A form on another site can send a POST, but not with this type
	if kind, _, err := mime.ParseMediaType(r.Header.Get("Content-Type")); err != nil || kind != "application/json" {
		fail(w, &apiError{http.StatusUnsupportedMediaType, "bad_request", "The content type must be application/json"})
		return
	}
	var args map[string]string
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, maxBody))
	if err := dec.Decode(&args); err != nil {
		fail(w, &apiError{http.StatusBadRequest, "bad_request", "The body must be an object with strings"})
		return
	}
	if _, err := dec.Token(); !errors.Is(err, io.EOF) {
		fail(w, &apiError{http.StatusBadRequest, "bad_request", "The body must be one object"})
		return
	}
	query, err := buildQuery(args)
	if err != nil {
		fail(w, &apiError{http.StatusBadRequest, "bad_request", err.Error()})
		return
	}
	h.pass(w, r, d, path, query)
}

func (h *hub) pass(w http.ResponseWriter, r *http.Request, d device, path, query string) {
	body, err := h.client.get(r.Context(), d, path, query)
	if err != nil {
		fail(w, err)
		return
	}
	send(w, http.StatusOK, body)
}

func fail(w http.ResponseWriter, err error) {
	var e *apiError
	if !errors.As(err, &e) {
		log.Printf("unexpected error: %v", err)
		e = &apiError{http.StatusInternalServerError, "internal", "Something went wrong in the hub"}
	}
	body, _ := json.Marshal(map[string]string{"error": e.code, "message": e.message})
	send(w, e.status, body)
}

func send(w http.ResponseWriter, status int, body []byte) {
	h := w.Header()
	h.Set("Content-Type", "application/json")
	h.Set("Cache-Control", "no-store")
	h.Set("X-Content-Type-Options", "nosniff")
	h.Set("Cross-Origin-Resource-Policy", "same-origin")
	w.WriteHeader(status)
	_, _ = w.Write(body)
}
