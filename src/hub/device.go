package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"regexp"
	"slices"
	"strings"
	"sync"
	"time"
	"unicode"
)

type device struct {
	ID   string `json:"id"`
	Name string `json:"name"`
	// Address is host:port of the HTTP server of the device.
	Address string `json:"address"`
	// Source tells how the hub knows the device: "config" or "discovered".
	Source string `json:"-"`
	// named tells that a person chose Name. If not, the name that the device has itself is better.
	named bool

	// What discovery has seen, if the device is from there.
	seen     identity
	lastSeen time.Time
}

// source is where devices come from: the configuration, and discovery. Devices that register themselves could be another.
// A source must only return addresses that its own configuration allows, because the hub sends requests to whatever is
// in the list.
type source interface {
	// devices is called for every request, so it returns what is known now and does not search.
	devices() []device
}

type staticDevices []device

func (s staticDevices) devices() []device { return s }

type sources []source

func (s sources) devices() []device {
	var all []device
	for _, one := range s {
		all = append(all, one.devices()...)
	}
	return all
}

const (
	deviceTimeout = 10 * time.Second // the web UI gives up after 12
	// A device has places for three HTTP clients. This leaves one for others.
	requestsPerDevice = 2
	maxAnswer         = 256 << 10 // a schema with all 96 commands is far below this
	maxRefusal        = 1 << 10
	maxArgs           = 16  // limits.hpp in the firmware
	maxQuery          = 500 // after encoding; the firmware takes 512
)

var (
	validCommand = regexp.MustCompile(`^api(/[A-Za-z0-9_]+){1,10}$`)
	validArgName = regexp.MustCompile(`^[A-Za-z0-9_]+$`)
)

// apiError is an error the browser gets to see. The codes are in src/ui/README.md.
type apiError struct {
	status  int
	code    string
	message string
}

func (e *apiError) Error() string { return e.message }

// deviceClient sends requests to devices.
type deviceClient struct {
	http    *http.Client
	timeout time.Duration
	mu      sync.Mutex
	places  map[string]chan struct{} // by address
}

func newDeviceClient() *deviceClient {
	return &deviceClient{
		http: &http.Client{
			// A device has no reason to send the hub elsewhere
			CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
			Transport: &http.Transport{
				Proxy: nil,
				// Devices close after each request. This also keeps Go from repeating a request after a connection
				// broke, which it does for a GET, and commands are GETs.
				DisableKeepAlives:      true,
				DisableCompression:     true,
				ResponseHeaderTimeout:  deviceTimeout,
				MaxResponseHeaderBytes: 8 << 10,
			},
		},
		timeout: deviceTimeout,
		places:  map[string]chan struct{}{},
	}
}

func (c *deviceClient) placesOf(address string) chan struct{} {
	c.mu.Lock()
	defer c.mu.Unlock()
	places, ok := c.places[address]
	if !ok {
		places = make(chan struct{}, requestsPerDevice)
		c.places[address] = places
	}
	return places
}

// get returns the JSON that the device answers. path and query must have been checked.
func (c *deviceClient) get(ctx context.Context, d device, path, query string) ([]byte, error) {
	ctx, cancel := context.WithTimeout(ctx, c.timeout)
	defer cancel()
	places := c.placesOf(d.Address)
	select {
	case places <- struct{}{}:
		defer func() { <-places }()
	case <-ctx.Done():
		return nil, &apiError{http.StatusServiceUnavailable, "device_busy", "The device is busy"}
	}

	target := url.URL{Scheme: "http", Host: d.Address, Path: "/" + path, RawQuery: query}
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, target.String(), nil)
	if err != nil {
		return nil, err
	}
	resp, err := c.http.Do(req)
	if err != nil {
		return nil, offline(err)
	}
	defer resp.Body.Close()
	switch resp.StatusCode {
	case http.StatusOK:
	case http.StatusForbidden:
		// A command without a good signature. The device says what is wrong with it
		var refusal struct{ Value string }
		if json.NewDecoder(io.LimitReader(resp.Body, maxRefusal)).Decode(&refusal) != nil || refusal.Value == "" {
			refusal.Value = "The device refused the command"
		}
		return nil, &apiError{http.StatusForbidden, "refused", refusal.Value}
	case http.StatusNotFound:
		return nil, &apiError{http.StatusNotFound, "not_found", "The device does not know this command"}
	default:
		return nil, &apiError{http.StatusBadGateway, "device_error", fmt.Sprintf("The device answered with status %d", resp.StatusCode)}
	}
	body, err := io.ReadAll(io.LimitReader(resp.Body, maxAnswer+1))
	if err != nil {
		return nil, offline(err)
	}
	if len(body) > maxAnswer || !json.Valid(body) {
		return nil, &apiError{http.StatusBadGateway, "device_error", "The device sent an answer the hub does not understand"}
	}
	return body, nil
}

// The message has no details, because errors from net/http contain the address and the arguments.
func offline(err error) error {
	status := http.StatusBadGateway
	if errors.Is(err, context.DeadlineExceeded) {
		status = http.StatusGatewayTimeout
	}
	return &apiError{status, "device_offline", "The device does not answer"}
}

// buildQuery writes arguments the way the firmware reads them, and refuses what it would refuse.
func buildQuery(args map[string]string) (string, error) {
	if len(args) > maxArgs {
		return "", errors.New("too many arguments")
	}
	pairs := make([]string, 0, len(args))
	for name, value := range args {
		if !validArgName.MatchString(name) {
			return "", errors.New("an argument has an invalid name")
		}
		if strings.ContainsFunc(value, unicode.IsControl) {
			return "", fmt.Errorf("the device cannot take control characters, and %s has some", name)
		}
		// QueryEscape writes + for a space, but to the firmware that is a plus. A plus in the value is %2B by now.
		pairs = append(pairs, name+"="+strings.ReplaceAll(url.QueryEscape(value), "+", "%20"))
	}
	slices.Sort(pairs)
	query := strings.Join(pairs, "&")
	if len(query) > maxQuery {
		return "", errors.New("the arguments are too long")
	}
	return query, nil
}
