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
	"os/signal"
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
	if err := run(cfg); err != nil {
		log.Fatal(err)
	}
}

func run(cfg config) error {
	handler, closeFiles, err := newHub(cfg, staticDevices(cfg.Devices))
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
	failed := make(chan error, 1)
	go func() { failed <- srv.ListenAndServe() }()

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
