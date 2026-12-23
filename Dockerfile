# Build PSP Minimal with the pspdev toolchain (includes psp-cfw-sdk for ARK-5 APIs).
#   docker build -t psp-minimal-builder .
#   docker run --rm -v "$PWD/dist:/src/dist" psp-minimal-builder
FROM pspdev/pspdev:latest

WORKDIR /src
COPY . .

# psp-cfw-sdk provides systemctrl.h and libarkctrl; fail early with a clear message if it is missing.
RUN test -f "$(psp-config --pspdev-path)/psp/include/systemctrl.h" \
    || (echo "ERROR: psp-cfw-sdk is not in this image. See docs/ARCHITECTURE.md" && exit 1)

RUN make -j"$(nproc)"
