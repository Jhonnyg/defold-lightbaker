#!/usr/bin/env bash

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" >/dev/null 2>&1 && pwd)"
REPO_ROOT="$(cd "${SCRIPT_DIR}/.." >/dev/null 2>&1 && pwd)"

detect_platform() {
    case "$(uname -s):$(uname -m)" in
        Darwin:arm64) echo "arm64-macos" ;;
        Darwin:x86_64) echo "x86_64-macos" ;;
        Linux:x86_64) echo "x86_64-linux" ;;
        Linux:aarch64|Linux:arm64) echo "arm64-linux" ;;
        MINGW*:x86_64|MSYS*:x86_64|CYGWIN*:x86_64) echo "x86_64-win32" ;;
        *)
            echo "Unsupported host: $(uname -s) $(uname -m)" >&2
            return 1
            ;;
    esac
}

PLATFORM="${1:-$(detect_platform)}"
if [[ "${SKIP_BUILD:-0}" != "1" ]]; then
    "${SCRIPT_DIR}/build_host_tool.sh" "${PLATFORM}"
fi

TOOL="${REPO_ROOT}/lightbaker/plugins/bin/${PLATFORM}/lightmap-bake"
if [[ "${PLATFORM}" == "x86_64-win32" ]]; then
    TOOL="${TOOL}.exe"
fi
[[ -x "${TOOL}" ]] || {
    echo "Host tool is missing or not executable: ${TOOL}" >&2
    exit 1
}

TEST_DIR="$(mktemp -d "${TMPDIR:-/tmp}/defold-lightbaker-first-cut.XXXXXX")"
trap 'rm -rf "${TEST_DIR}"' EXIT

FIXTURE="${REPO_ROOT}/examples/cornell/cornell.gltf"
GENERATED="${TEST_DIR}/cornell-lightmapped.glb"

SELF_TEST_OUTPUT="$("${TOOL}" --self-test)"
echo "${SELF_TEST_OUTPUT}"
if [[ "${PLATFORM}" == "arm64-linux" ]]; then
    echo "${SELF_TEST_OUTPUT}" | grep -F '"denoiser":"bilateral"' >/dev/null
else
    echo "${SELF_TEST_OUTPUT}" | grep -F '"denoiser":"oidn-rtlightmap"' >/dev/null
fi
"${TOOL}" --inspect-glb "${FIXTURE}" | grep -F '"triangles":3990' >/dev/null
"${TOOL}" --generate-uv "${FIXTURE}" "${GENERATED}" --resolution 128 --padding 4
"${TOOL}" --validate-uv "${GENERATED}" --resolution 128 | grep -F '"status":"ok"' >/dev/null

bake_fixture() {
    local stem="$1"
    local denoise_iterations="${2:-1}"
    "${TOOL}" --bake "${GENERATED}" \
        --output "${TEST_DIR}/${stem}.hdr" \
        --preview "${TEST_DIR}/${stem}.png" \
        --width 128 --height 128 --samples 4 --bounces 2 --padding 4 \
        --seed 1337 --denoise-iterations "${denoise_iterations}" --firefly-clamp 8 \
        --ambient 1,1,1,0.03 \
        --directional 0.4,-1,-0.2,1,0.95,0.9,1.0 \
        --point 0,2.5,-1.25,1,0.92,0.8,3,8 \
        --spot 0,2.8,-1.5,0,-1,0,0.7,0.8,1,2,8,25,50
}

bake_fixture first
bake_fixture second
DISABLED_DIAGNOSTICS="$(bake_fixture disabled 0)"
echo "${DISABLED_DIAGNOSTICS}"
echo "${DISABLED_DIAGNOSTICS}" | grep -F '"denoiser":"disabled"' >/dev/null
cmp "${TEST_DIR}/first.hdr" "${TEST_DIR}/second.hdr"
cmp "${TEST_DIR}/first.png" "${TEST_DIR}/second.png"

# Windows separators must survive JSON decoding, including \t and \n.
# On Unix these backslashes are literal characters in the filenames.
(
    cd "${TEST_DIR}"
    mkdir paths
    diagnostics="$("${TOOL}" --bake "${GENERATED}" \
        --output 'paths\test.hdr' --preview 'paths\new.png' \
        --width 128 --height 128 --samples 1 --bounces 1 --denoise-iterations 0)"
    grep -Fq '"output":"paths\\test.hdr"' <<< "$diagnostics"
    grep -Fq '"preview":"paths\\new.png"' <<< "$diagnostics"
)

# Artistic GI controls must affect bounced illumination while retaining the
# deterministic direct/indirect transport path.
BOOSTED_DIAGNOSTICS="$("${TOOL}" --bake "${GENERATED}" \
    --output "${TEST_DIR}/boosted.hdr" \
    --preview "${TEST_DIR}/boosted.png" \
    --width 128 --height 128 --samples 4 --bounces 2 --padding 4 \
    --seed 1337 --denoise-iterations 1 --firefly-clamp 8 \
    --indirect-intensity 2 --indirect-saturation 1.25 \
    --ambient 1,1,1,0.03 \
    --directional 0.4,-1,-0.2,1,0.95,0.9,1.0 \
    --point 0,2.5,-1.25,1,0.92,0.8,3,8 \
    --spot 0,2.8,-1.5,0,-1,0,0.7,0.8,1,2,8,25,50)"
echo "${BOOSTED_DIAGNOSTICS}" | grep -F '"indirect_intensity":2' >/dev/null
echo "${BOOSTED_DIAGNOSTICS}" | grep -F '"indirect_saturation":1.25' >/dev/null
if cmp -s "${TEST_DIR}/first.hdr" "${TEST_DIR}/boosted.hdr"; then
    echo "Indirect artistic controls did not change the baked HDR output" >&2
    exit 1
fi

bake_probes() {
    local stem="$1"
    "${TOOL}" --bake-probes "${FIXTURE}" \
        --output "${TEST_DIR}/${stem}.probevol" \
        --preview "${TEST_DIR}/${stem}.png" \
        --bounds-min -1.5,0.3,-3.5 --bounds-max 1.5,3.3,-0.5 \
        --grid 5,5,5 --samples 8 --bounces 2 --seed 1337 \
        --ambient 1,1,1,0.03 \
        --point -0.069322,3.280913,-1.976472,1,1,0.7019608,3,8
}

PROBE_DIAGNOSTICS="$(bake_probes probes-first)"
echo "${PROBE_DIAGNOSTICS}"
echo "${PROBE_DIAGNOSTICS}" | grep -F '"format_version":1' >/dev/null
echo "${PROBE_DIAGNOSTICS}" | grep -F '"sh_order":1' >/dev/null
echo "${PROBE_DIAGNOSTICS}" | grep -F '"probes":125' >/dev/null
echo "${PROBE_DIAGNOSTICS}" | grep -F '"repaired":2' >/dev/null
bake_probes probes-second >/dev/null
cmp "${TEST_DIR}/probes-first.probevol" "${TEST_DIR}/probes-second.probevol"
cmp "${TEST_DIR}/probes-first.png" "${TEST_DIR}/probes-second.png"

BOOSTED_PROBE_DIAGNOSTICS="$("${TOOL}" --bake-probes "${FIXTURE}" \
    --output "${TEST_DIR}/probes-boosted.probevol" \
    --preview "${TEST_DIR}/probes-boosted.png" \
    --bounds-min -1.5,0.3,-3.5 --bounds-max 1.5,3.3,-0.5 \
    --grid 5,5,5 --samples 8 --bounces 2 --seed 1337 \
    --indirect-intensity 2 --indirect-saturation 1.25 \
    --ambient 1,1,1,0.03 \
    --point -0.069322,3.280913,-1.976472,1,1,0.7019608,3,8)"
echo "${BOOSTED_PROBE_DIAGNOSTICS}" | grep -F '"indirect_intensity":2' >/dev/null
echo "${BOOSTED_PROBE_DIAGNOSTICS}" | grep -F '"indirect_saturation":1.25' >/dev/null
if cmp -s "${TEST_DIR}/probes-first.probevol" "${TEST_DIR}/probes-boosted.probevol"; then
    echo "Indirect artistic controls did not change the probe coefficients" >&2
    exit 1
fi
cmp "${TEST_DIR}/probes-first_diagnostics.json" "${TEST_DIR}/probes-second_diagnostics.json"
grep -F '"sh_basis": "real_l1_color_major_l00_l1x_l1y_l1z"' \
    "${TEST_DIR}/probes-first_diagnostics.json" >/dev/null
grep -F '"indirect_bounces": 2' \
    "${TEST_DIR}/probes-first_diagnostics.json" >/dev/null
grep -F '"preview_panels": ["irradiance","validity","relocation_distance","sample_variance"]' \
    "${TEST_DIR}/probes-first_diagnostics.json" >/dev/null
"${TOOL}" --inspect-probe-volume "${TEST_DIR}/probes-first.probevol" \
    | grep -F '"grid":[5,5,5],"sh_order":1,"probes":125' >/dev/null

# The baker keeps L1 as the default but supports an explicit nine-coefficient
# per-channel L2 projection for stronger directional fidelity.
L2_DIAGNOSTICS="$("${TOOL}" --bake-probes "${FIXTURE}" \
    --output "${TEST_DIR}/probes-l2.probevol" \
    --preview "${TEST_DIR}/probes-l2.png" \
    --bounds-min -1.5,0.3,-3.5 --bounds-max 1.5,3.3,-0.5 \
    --grid 2,2,2 --sh-order 2 --samples 4 --bounces 1 --seed 1337 \
    --ambient 1,1,1,0.03 \
    --point -0.069322,3.280913,-1.976472,1,1,0.7019608,3,8)"
echo "${L2_DIAGNOSTICS}" | grep -F '"sh_order":2' >/dev/null
"${TOOL}" --inspect-probe-volume "${TEST_DIR}/probes-l2.probevol" \
    | grep -F '"grid":[2,2,2],"sh_order":2,"probes":8' >/dev/null
grep -F '"sh_basis": "real_l2_color_major_l00_l1x_l1y_l1z_l2xy_l2yz_l2zz_l2xz_l2xx_minus_yy"' \
    "${TEST_DIR}/probes-l2_diagnostics.json" >/dev/null

# Test probe requests without lightmap UVs.
"${TOOL}" --bake-probes "${REPO_ROOT}/utils/testdata/schema/cornell_probe_request.textproto" \
    --output "${TEST_DIR}/request.probevol" \
    --preview "${TEST_DIR}/request.png"
REQUEST_INSPECTION="$("${TOOL}" --inspect-probe-volume "${TEST_DIR}/request.probevol")"
echo "${REQUEST_INSPECTION}" | grep -F '"grid":[2,2,2],"sh_order":1,"probes":8' >/dev/null
echo "${REQUEST_INSPECTION}" | grep -F '"has_lighting":true' >/dev/null

# The fixture contains only an emitter and allows zero bounces. With runtime
# direct lighting enabled, neither primary emitter sampling strategy may light a probe.
sed 's/max_bounces: 0/max_bounces: 0 exclude_direct_emission: true/' \
    "${REPO_ROOT}/utils/testdata/schema/cornell_probe_request.textproto" > "${TEST_DIR}/bounce-only.textproto"
"${TOOL}" --bake-probes "${TEST_DIR}/bounce-only.textproto" \
    --output "${TEST_DIR}/bounce-only.probevol" --preview "${TEST_DIR}/bounce-only.png"
"${TOOL}" --inspect-probe-volume "${TEST_DIR}/bounce-only.probevol" \
    | grep -F '"has_lighting":false' >/dev/null

# Classify three obstructed sample positions and relocate them without changing the grid.
OBSTRUCTED_DIAGNOSTICS="$("${TOOL}" --bake-probes \
    "${REPO_ROOT}/utils/testdata/schema/obstructed_probe_request.textproto" \
    --output "${TEST_DIR}/obstructed.probevol" \
    --preview "${TEST_DIR}/obstructed.png")"
echo "${OBSTRUCTED_DIAGNOSTICS}"
echo "${OBSTRUCTED_DIAGNOSTICS}" | grep -F '"probes":5,"valid":2,"relocated":3' >/dev/null
echo "${OBSTRUCTED_DIAGNOSTICS}" | grep -F '"inside":1,"too_close":2,"failed_relocations":0,"unrelocatable":0' >/dev/null
"${TOOL}" --inspect-probe-volume "${TEST_DIR}/obstructed.probevol" \
    | grep -F '"grid":[5,1,1],"sh_order":1,"probes":5,"valid":2,"relocated":3' >/dev/null

echo "Lightmap and probe smoke tests passed (${PLATFORM})"
