// lanot-hub is the way in to the devices: it serves the web UI and passes its calls on to the devices, so that a
// browser only talks to the hub. See README.md.
package main

import (
	"context"
	"errors"
	"flag"
	"fmt"
	"log"
	"net/http"
	"os"
	"os/signal"
	"sync"
	"syscall"
	"time"

	"github.com/wshno/static-server/staticserver"
)

// version is set at build time with -ldflags "-X main.version=...".
var version = "dev"

func main() {
	configPath := flag.String("config", "", "configuration file (default $LANOT_HUB_CONFIG, else "+defaultConfigPath+" when it exists)")
	healthcheck := flag.Bool("healthcheck", false, "exit 0 if the hub on the configured address answers; for a container HEALTHCHECK")
	showVersion := flag.Bool("version", false, "print the version and exit")
	add := flag.Bool("add-firmware", false, "read an image from standard input, check it, put it in the catalogue and exit")
	remove := flag.String("remove-firmware", "", "take the image of `device/chip/board` out of the catalogue and exit")
	flag.Parse()

	if *showVersion {
		fmt.Println(version)
		return
	}
	cfg, err := loadConfig(*configPath)
	if err != nil {
		log.Fatalf("config: %v", err)
	}
	if *healthcheck {
		if err := staticserver.Healthcheck(cfg.Listen); err != nil {
			log.Fatal(err)
		}
		return
	}
	if *add {
		added, err := addFirmware(cfg.Firmware, os.Stdin)
		if err != nil {
			log.Fatalf("not added: %v", err)
		}
		fmt.Println(added)
		return
	}
	if *remove != "" {
		if err := removeFirmware(cfg.Firmware, *remove); err != nil {
			log.Fatalf("not removed: %v", err)
		}
		return
	}
	if err := run(cfg); err != nil {
		log.Fatal(err)
	}
}

func run(cfg config) error {
	client := newDeviceClient()
	devices := sources{staticDevices(cfg.Devices)}
	var found *discovery
	if cfg.Discovery.Enabled {
		var err error
		if found, err = newDiscovery(cfg, client); err != nil {
			return fmt.Errorf("discovery: %w", err)
		}
		devices = append(devices, found)
	}
	var images *catalogue
	if cfg.Firmware.enabled() {
		images = newCatalogue(cfg.Firmware)
		images.now() // for the log
	}
	handler, closeFiles, err := newHub(cfg, client, devices, found, images)
	if err != nil {
		return err
	}
	defer closeFiles()
	srv := &http.Server{
		Addr:              cfg.Listen,
		Handler:           handler,
		ReadHeaderTimeout: 10 * time.Second,
		ReadTimeout:       15 * time.Second,
		WriteTimeout:      30 * time.Second, // more than deviceTimeout
		IdleTimeout:       120 * time.Second,
		MaxHeaderBytes:    16 << 10,
	}

	ctx, stop := signal.NotifyContext(context.Background(), syscall.SIGINT, syscall.SIGTERM)
	defer stop()
	if found != nil {
		log.Printf("discovery: %d addresses in %v, every %v", len(cfg.Discovery.addresses()), cfg.Discovery.ranges, cfg.Discovery.interval)
		if cfg.Discovery.AutoAdd {
			log.Print("discovery: autoAdd is on: the hub uses whatever answers in these ranges, see README.md")
		} else if cfg.Discovery.StateFile == "" {
			log.Print("discovery: stateFile is not set: approvals are lost when the hub stops")
		}
		var scans sync.WaitGroup
		scans.Go(func() { found.run(ctx) })
		defer scans.Wait()
		defer stop()
	}
	failed := make(chan error, 2)
	go func() { failed <- srv.ListenAndServe() }()
	if images != nil {
		fetches := newFirmwareServer(cfg.Firmware, images)
		// A device whose transfer is cut off tries again when someone tells it to, so nothing waits for that
		defer fetches.Close()
		go func() { failed <- fetches.ListenAndServe() }()
		log.Printf("firmware: images for devices on %s, without a login", cfg.Firmware.Listen)
		if images.releases != nil {
			var checks sync.WaitGroup
			checks.Go(func() { images.releases.run(ctx) })
			defer checks.Wait()
			defer stop()
		}
	}

	log.Printf("lanot-hub %s: %d devices, on %s", version, len(cfg.Devices), cfg.Listen)
	if len(cfg.AllowedHosts) == 0 {
		log.Print("allowedHosts is not set: any web page can reach the hub through DNS rebinding, see README.md")
	}
	select {
	case err := <-failed:
		return err
	case <-ctx.Done():
	}
	shutdown, cancel := context.WithTimeout(context.Background(), 15*time.Second)
	defer cancel()
	if err := srv.Shutdown(shutdown); err != nil && !errors.Is(err, context.DeadlineExceeded) {
		return err
	}
	return nil
}
