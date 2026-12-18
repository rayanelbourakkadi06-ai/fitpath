# fitpath container image
#
# Four stages, each with one job:
#   compile  - build the program and the unit tests (strict warnings)
#   verify   - run the unit tests; a failing test stops the build here
#   web      - server.py + the same tested binary, for Kubernetes
#   runtime  - FROM scratch: only the static program, run as non-root
#
# Build:  docker build -t fitpath:1.0 .                         (runtime)
#         docker build --target web -t fitpath-web:1.0 .        (web)
# Run:    docker run --rm fitpath:1.0 sex=m age=25 height=180 weight=90 \
#             goal=85 activity=moderate pace=normal

# ---------------------------------------------------------------------
FROM alpine:3.22 AS compile

# musl (Alpine's C library) links fully static binaries cleanly, so the
# result runs on an image with no C library at all.
# Package versions are not pinned: Alpine removes old versions from its
# mirrors, so a pin would break the build within weeks.
# hadolint ignore=DL3018
RUN apk add --no-cache gcc musl-dev

# All build work happens in one folder, so later stages know where
# the binaries are (/src/fitpath, /src/test_fitpath).
WORKDIR /src
# Only the four C files: the build cannot depend on anything else.
COPY fitpath_core.h fitpath_core.c fitpath.c test_fitpath.c ./

# Same flags as on the laptop, so "works on my machine" means the same
# thing here. -static: no shared libraries needed at runtime.
RUN gcc -std=c11 -O2 -Wall -Wextra -Werror -pedantic -static \
        -o fitpath fitpath.c fitpath_core.c -lm \
 && gcc -std=c11 -O2 -Wall -Wextra -Werror -pedantic \
        -o test_fitpath test_fitpath.c fitpath_core.c -lm

# ---------------------------------------------------------------------
FROM compile AS verify

# BuildKit skips stages that the final image does not need. The runtime
# stage copies the binary FROM HERE (not from compile), so this stage
# always runs, and its RUN fails the whole build if any test fails.
RUN ./test_fitpath

# ---------------------------------------------------------------------
FROM gcr.io/distroless/python3-debian12:nonroot AS web

# Inside a Kubernetes pod there is no Docker to call, so the web image
# carries the fitpath binary itself and server.py runs it directly
# (FITPATH_BIN mode). The binary comes from verify, so it is tested too.
# This stage sits BEFORE runtime on purpose: a plain "docker build"
# builds the LAST stage, which must stay the small CLI image.
ARG VERSION=1.0
# Version label, so "docker inspect" shows which version an image is.
LABEL org.opencontainers.image.title="fitpath-web" \
      org.opencontainers.image.description="fitpath web wizard (server.py) with the fitpath binary built in" \
      org.opencontainers.image.version="${VERSION}"

# The binary from verify, i.e. one that passed the unit tests.
COPY --from=verify /src/fitpath /usr/local/bin/fitpath
# The web server and the page it serves.
COPY server.py index.html /app/

# 0.0.0.0 so the Service can reach the pod; 127.0.0.1 would only accept
# connections from inside the container itself.
ENV FITPATH_BIN=/usr/local/bin/fitpath \
    HOST=0.0.0.0 \
    PORT=8080 \
    PYTHONDONTWRITEBYTECODE=1

# Numeric non-root user (same reason as in runtime below).
USER 65532:65532
# Documents the port server.py listens on; the Service targets it.
EXPOSE 8080
# Exec form: python is PID 1 and gets Kubernetes' stop signal directly.
ENTRYPOINT ["/usr/bin/python3.11", "/app/server.py"]

# ---------------------------------------------------------------------
# scratch is an EMPTY image: no shell, no C library, no users file.
# That works because the binary is fully static (-static above).
FROM scratch AS runtime

# Build argument: docker build --build-arg VERSION=1.0 ...
ARG VERSION=1.0
# Version label (read by test.sh: "image has a version label").
LABEL org.opencontainers.image.title="fitpath" \
      org.opencontainers.image.description="Week-by-week weight and calorie target projector (estimate, not medical advice)" \
      org.opencontainers.image.version="${VERSION}"

# Copied from verify (not compile), so only a tested binary ships.
COPY --from=verify /src/fitpath /usr/local/bin/fitpath

# uid/gid 65532: an unprivileged user. scratch has no /etc/passwd, so
# it MUST be a number - and that is also hadolint's rule DL3066.
# Numeric on purpose (hadolint DL3066): a name only means something
# inside the image, but a number lets Kubernetes' runAsNonRoot check
# that the user is not root without looking inside.
USER 65532:65532

# Exec form (no shell exists anyway): arguments to "docker run" go
# straight to fitpath as its key=value inputs.
ENTRYPOINT ["/usr/local/bin/fitpath"]
