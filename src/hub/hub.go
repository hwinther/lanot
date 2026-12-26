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
	"time"

	"github.com/wshno/static-server/staticserver"
)

const maxBody = 4 << 10

// What can be read from a device without a command.
var readable = []string{"schema/v2", "version", "uname", "uptime", "sysinfo", "auth", "name"}

// The only commands outside the node tree. Devices take them with a signature, which the hub passes on: it has no keys.
const (
	restart = "reset"
	rename  = "name"
)

type hub struct {
	cfg    config
	source source
	found  *discovery // nil when it is off
	images *catalogue // nil when it is off
	client *deviceClient
	status *statusBoard
}

// newHub returns the handler for everything the hub serves, and a function that closes the files of the web UI.
func newHub(cfg config, client *deviceClient, devices source, found *discovery, images *catalogue) (http.Handler, func(), error) {
	h := &hub{cfg: cfg, source: devices, found: found, images: images, client: client, status: newStatusBoard(client, nil)}
	if found != nil {
		h.status.told = found.told
	}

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
	api.HandleFunc("POST /hub/v1/devices/{id}/"+restart, h.restart)
	api.HandleFunc("POST /hub/v1/devices/{id}/"+rename, h.rename)
	if found != nil {
		api.HandleFunc("POST /hub/v1/discovery/{id}/approve", h.approve)
		api.HandleFunc("POST /hub/v1/discovery/{id}/forget", h.forget)
	}
	if images != nil {
		api.HandleFunc("GET /hub/v1/firmware", images.list)
	}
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
// readBody() adds a third, the content type. None of this is a login.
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
	fail(w, &apiError{http.StatusNotFound, "unknown_device",
		"The hub does not have this device: it was never added, was forgotten, or something else answers at its address"})
	return device{}, false
}

// list answers at once with what is known. Asking for it is what makes the hub check on the devices.
func (h *hub) list(w http.ResponseWriter, _ *http.Request) {
	type item struct {
		ID       string    `json:"id"`
		Name     string    `json:"name"`
		Named    bool      `json:"named,omitempty"`
		OwnName  string    `json:"ownName,omitempty"`
		Source   string    `json:"source"`
		Address  string    `json:"address"`
		Status   string    `json:"status"`
		Device   string    `json:"device,omitempty"`
		Chip     string    `json:"chip,omitempty"`
		Board    string    `json:"board,omitempty"`
		Version  string    `json:"version,omitempty"`
		LastSeen time.Time `json:"lastSeen,omitzero"`
		Firmware *offer    `json:"firmware,omitempty"`
	}
	items := []item{}
	devices := h.source.devices()
	known := h.status.look(devices)
	for _, d := range devices {
		now := known[d.ID]
		chip, board := now.seen.parts()
		// What a person called it here comes first: a device can say anything about itself
		name := d.Name
		if !d.named && now.seen.own != "" {
			name = now.seen.own
		}
		var firmware *offer
		if h.images != nil {
			firmware = h.images.offerFor(now.seen)
		}
		items = append(items, item{
			d.ID, name, d.named, now.seen.own, d.Source, d.Address, now.status, now.seen.device, chip, board, now.version,
			now.lastSeen.UTC().Truncate(time.Second), firmware,
		})
	}
	answer := map[string]any{"devices": items}
	if h.found != nil {
		answer["found"] = h.found.found()
	}
	sendJSON(w, answer)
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
	h.run(w, r, d, path)
}

func (h *hub) restart(w http.ResponseWriter, r *http.Request) {
	if d, ok := h.find(w, r); ok {
		h.run(w, r, d, restart)
	}
}

func (h *hub) rename(w http.ResponseWriter, r *http.Request) {
	if d, ok := h.find(w, r); ok {
		h.run(w, r, d, rename)
		h.status.renamed(d.ID)
	}
}

// run sends a command with the arguments in the body to a device.
func (h *hub) run(w http.ResponseWriter, r *http.Request, d device, path string) {
	args, err := readBody(w, r)
	if err != nil {
		fail(w, err)
		return
	}
	query, err := buildQuery(args)
	if err != nil {
		fail(w, &apiError{http.StatusBadRequest, "bad_request", err.Error()})
		return
	}
	h.pass(w, r, d, path, query)
}

// readBody takes an object with strings, which is what every POST to the hub has.
func readBody(w http.ResponseWriter, r *http.Request) (map[string]string, error) {
	// A form on another site can send a POST, but not with this type
	if kind, _, err := mime.ParseMediaType(r.Header.Get("Content-Type")); err != nil || kind != "application/json" {
		return nil, &apiError{http.StatusUnsupportedMediaType, "bad_request", "The content type must be application/json"}
	}
	var body map[string]string
	dec := json.NewDecoder(http.MaxBytesReader(w, r.Body, maxBody))
	if err := dec.Decode(&body); err != nil {
		return nil, &apiError{http.StatusBadRequest, "bad_request", "The body must be an object with strings"}
	}
	if _, err := dec.Token(); !errors.Is(err, io.EOF) {
		return nil, &apiError{http.StatusBadRequest, "bad_request", "The body must be one object"}
	}
	return body, nil
}

func (h *hub) approve(w http.ResponseWriter, r *http.Request) {
	body, err := readBody(w, r)
	for key := range body {
		if key != "device" && key != "name" {
			err = &apiError{http.StatusBadRequest, "bad_request", "The body can have device and name"}
		}
	}
	if err == nil {
		err = h.found.approve(r.PathValue("id"), body["device"], body["name"])
	}
	done(w, err)
}

func (h *hub) forget(w http.ResponseWriter, r *http.Request) {
	_, err := readBody(w, r)
	if err == nil {
		err = h.found.forget(r.PathValue("id"))
	}
	done(w, err)
}

func done(w http.ResponseWriter, err error) {
	if err != nil {
		fail(w, err)
		return
	}
	send(w, http.StatusOK, []byte("{}"))
}

func (h *hub) pass(w http.ResponseWriter, r *http.Request, d device, path, query string) {
	body, err := h.client.get(r.Context(), d, path, query)
	if err != nil {
		fail(w, err)
		return
	}
	h.status.answered(d.ID)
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

func sendJSON(w http.ResponseWriter, answer any) {
	body, err := json.Marshal(answer)
	if err != nil {
		fail(w, err)
		return
	}
	send(w, http.StatusOK, body)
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
