# ADR 001: Oboe over a Custom USB Driver

- **Status:** Accepted
- **Date:** 2026-12-01

## Context

The DAW targets a Xiaomi Pad 7 and Focusrite Scarlett Solo 3rd Gen over USB Audio Class.
Android already provides a system USB audio stack, while Oboe offers a supported C++ API
that selects AAudio or OpenSL ES as appropriate for the device and OS version.
A user-space `libusb` driver would compete with system device ownership and require the
application to reproduce enumeration, permissions, streaming, format negotiation, and
lifecycle behavior already handled by Android. It would also narrow device compatibility
and increase maintenance and latency risk.

The Scarlett Solo provides hardware Direct Monitor. Live input monitoring can therefore
remain in the interface rather than making an avoidable round trip through app software.
The DAW still captures input and plays its output through the normal Android audio route.

## Decision

Use Google Oboe with Android's system USB Audio Class stack for device input and output.
Do not implement a custom `libusb`/user-space USB audio driver. Use the Scarlett Solo's
hardware Direct Monitor for live input monitoring; software input monitoring is off by
default. Validate negotiated channels, sample rate, route changes, and recording on target
hardware rather than assuming a specific backend configuration.

## Consequences

- Android retains responsibility for USB permissions, device lifecycle, and transport.
- Oboe provides a portable native stream API while actual backend behavior remains device-dependent.
- Hardware monitoring avoids adding app-buffer latency to the direct input monitor path.
- The application must test real USB routing and report unsupported configurations clearly.
- Device-specific latency and channel behavior still require hardware integration tests.
- No custom driver code or direct `libusb` dependency is introduced.
