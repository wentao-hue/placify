#!/bin/bash
# Targeted DQN retraining for omnetpp and astar (problematic workloads)
#
# Changes vs main run:
#   num_episodes : 400 → 800   (more training time)
#   epsilon_decay: 0.01 → 0.005 (exploration lasts until ep200 instead of ep100)
#
# Output: results/hmm-<size>/dqn_v3/<workload>.{stats,log}
#         (does NOT overwrite existing dqn/ results)
#
# Usage: ./run_dqn_targeted.sh

set -uo pipefail

RAMULATOR="./ramulator"
DECOMP_DIR="./cputraces_decompressed"
RESULT_DIR="./results"
CONFIG_DIR="./configs"

# Only the two problematic workloads
WORKLOADS=(471.omnetpp 473.astar)
DRAM_SIZES=(8MB 16MB 32MB 64MB)

NCORES=$(sysctl -n hw.logicalcpu 2>/dev/null || nproc)
MAX_JOBS=8   # 8 experiments total, run all in parallel
echo "Cores: ${NCORES}  jobs: 8 (omnetpp+astar × 4 sizes)"

# ── Build ─────────────────────────────────────────────────────────────────────
if [ ! -f "$RAMULATOR" ]; then
    echo "=== Building ramulator ==="
    if command -v clang++ &>/dev/null; then
        make -j${NCORES} CXX=clang++ ramulator || { echo "Build failed"; exit 1; }
    else
        make -j${NCORES} CXX=g++ ramulator || { echo "Build failed"; exit 1; }
    fi
fi

# ── Decompress traces ─────────────────────────────────────────────────────────
mkdir -p "$DECOMP_DIR"
for wl in "${WORKLOADS[@]}"; do
    dest="${DECOMP_DIR}/${wl}"
    if [ ! -f "$dest" ]; then
        src="${DECOMP_DIR%_decompressed}/cputraces/${wl}.gz"
        [ -f "cputraces/${wl}.gz" ] || { echo "ERROR: cputraces/${wl}.gz not found"; exit 1; }
        echo "  decompressing ${wl}..."
        gunzip -c "cputraces/${wl}.gz" > "$dest"
    fi
done

# ── Run ───────────────────────────────────────────────────────────────────────
echo ""
echo "=== Targeted retraining: omnetpp + astar × 4 sizes × 800 ep ==="
echo "    epsilon_decay=0.005 → exploration until ep200"
echo "    $(date)"
echo ""

total=0; launched=0; skipped=0

for size in "${DRAM_SIZES[@]}"; do
    outdir="${RESULT_DIR}/hmm-${size}/dqn_v3"
    mkdir -p "$outdir"
    cfg="${CONFIG_DIR}/HMM-${size}-v3.cfg"

    for wl in "${WORKLOADS[@]}"; do
        out="${outdir}/${wl}.stats"
        ((total++))

        if [ -f "$out" ] && [ -s "$out" ]; then
            echo "  skip  hmm-${size}/dqn_v3/${wl}"
            ((skipped++))
            continue
        fi

        echo "  launch hmm-${size}/dqn_v3/${wl}"
        (
            "$RAMULATOR" "$cfg" --mode=cpu \
                --stats "$out" \
                "${DECOMP_DIR}/${wl}" \
                > "${outdir}/${wl}.log" 2>&1
            echo "  done  hmm-${size}/dqn_v3/${wl}"
        ) &
        ((launched++))
    done
done

echo ""
echo "  Summary: total=${total}  launched=${launched}  skipped=${skipped}"
echo ""
echo "=== Waiting for all jobs ==="
echo "    (800 episodes each — ~2× longer than standard run)"
wait
echo "=== Done. $(date) ==="

# ── Results check ─────────────────────────────────────────────────────────────
echo ""
echo "=== Results ==="
for size in "${DRAM_SIZES[@]}"; do
    for wl in "${WORKLOADS[@]}"; do
        log="${RESULT_DIR}/hmm-${size}/dqn_v3/${wl}.log"
        ep=$(grep -c "\[EVAL\]" "$log" 2>/dev/null || true)
        cyc=$(grep "\[EVAL\]" "$log" 2>/dev/null | tail -1 | grep -oP "cycles=\K[0-9]+" || echo "N/A")
        printf "  hmm-%-6s  %-20s  eval_ep=%s  cycles=%s\n" \
               "$size" "$wl" "${ep:-0}" "$cyc"
    done
done
