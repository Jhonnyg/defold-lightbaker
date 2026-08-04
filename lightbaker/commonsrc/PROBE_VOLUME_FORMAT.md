# Probe-volume interchange

`lightbaker_ddf.proto` defines the two versioned messages introduced by
PV-003:

- `ProbeBakeRequest` embeds the existing `BakeScene` and adds only probe-grid
  settings. It does not duplicate Defold light or material representations.
- `ProbeVolumeData` is the host result consumed by later Bob and runtime cuts.

Version 1 uses an axis-aligned, X-fastest regular grid. Every `ProbeData`
contains a nominal grid position, a relocation offset, validity, and real
spherical-harmonic coefficients. Coefficients are color-major: all red
coefficients, followed by green and blue. The coefficient count for each color
is `(sh_order + 1)^2`.

PV-003 emits `sh_order = 0`, storing the current average incoming radiance as
one RGB coefficient. PV-009 will define and validate the world-space L1 basis
and emit twelve values without changing this message. Until PV-006 and PV-007,
validity is `PROBE_VALIDITY_UNKNOWN` and relocation is zero.

The host accepts binary requests and text-format requests for fixtures and
debugging. Production producers should use deterministic binary protobufs.
