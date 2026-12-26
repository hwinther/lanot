# lanot-hub with the web UI. Run from the root of the repository:
#
#   docker build --target test -f src/hub/Dockerfile .
#   docker build -t lanot-hub -f src/hub/Dockerfile .
FROM --platform=$BUILDPLATFORM node:24.24.0-alpine3.24@sha256:0a86784c21bbebb1d901d01fcfb06659da580c0d7e81a712d93e4fa2fb3a89f0 AS ui
WORKDIR /ui
COPY src/ui/package.json src/ui/package-lock.json ./
RUN npm ci --no-audit --no-fund
COPY src/ui/ ./
RUN npm run build

FROM --platform=$BUILDPLATFORM golang:1.27.5-trixie@sha256:9e90ede802d84ae4c908cea5ebd9751386bd5c925d94e51c45b38844341e4e50 AS source
WORKDIR /repo/src/hub
COPY src/hub/go.mod src/hub/go.sum ./
RUN go mod download && go mod verify
COPY src/hub/ ./

FROM source AS test
COPY src/ui/test/schema.json ../ui/test/schema.json
# Images made with the tool that the firmware is packed with
COPY src/firmware/tools/ota_image.py src/firmware/tools/release.py /tools/
RUN sh testdata/images.sh /tools /images
ENV LANOT_TEST_IMAGES=/images
RUN test -z "$(gofmt -l .)" && go mod tidy -diff && go vet ./... && go test -race ./...

FROM source AS compile
ARG TARGETOS
ARG TARGETARCH
ARG APP_VERSION=dev
RUN CGO_ENABLED=0 GOOS=$TARGETOS GOARCH=$TARGETARCH \
    go build -trimpath -ldflags="-s -w -X main.version=${APP_VERSION}" -o /out/lanot-hub .

FROM gcr.io/distroless/static-debian13:nonroot@sha256:8ce6dd87e9823c5b48dcfb2c8604714ccb351ce59607327bcc4957448da279b5
COPY --from=compile /out/lanot-hub /usr/bin/lanot-hub
COPY --from=ui /ui/dist/hub.html /public/index.html
EXPOSE 8080 8081
HEALTHCHECK --interval=30s --timeout=5s CMD ["/usr/bin/lanot-hub", "-healthcheck"]
ENTRYPOINT ["/usr/bin/lanot-hub"]
