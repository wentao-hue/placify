#!/bin/bash
# PARL paper reproduction experiments
# Usage: ./run_experiments.sh
# Outputs: results/<config>/<policy>/<workload>.stats

RAMULATOR="./ramulator"
TRACE_DIR="../cputraces"
RESULT_DIR="./results"
CONFIG_DIR="./configs"

PARL_EPISODES=100   # PARL 训练 episode 数

WORKLOADS=(
    429.mcf
    456.hmmer
    462.libquantum
    433.milc
    450.soplex
    471.omnetpp
    473.astar
    436.cactusADM
)

DRAM_SIZES=(8MB 16MB 32MB 64MB)
HMM_POLICIES=(parl dram-first random round-robin)

MAX_JOBS=$(( $(nproc) / 2 ))  # use half the cores; adjust as needed

# wait until running background jobs drop below MAX_JOBS
throttle() {
    while [ "$(jobs -rp | wc -l)" -ge "$MAX_JOBS" ]; do
        wait -n 2>/dev/null || sleep 1
    done
}

# ── Step 0: build ─────────────────────────────────────────────────────────
if [ ! -f "$RAMULATOR" ]; then
    echo "=== Building ==="
    make -j$(nproc) ramulator
    echo ""
else
    echo "=== Skipping build (ramulator already exists) ==="
fi

# ── Step 1: DRAM-unlimited baseline ───────────────────────────────────────
echo "=== Launching DRAM-unlimited baseline ==="
mkdir -p "$RESULT_DIR/unlimited"
for wl in "${WORKLOADS[@]}"; do
    out="$RESULT_DIR/unlimited/${wl}.stats"
    if [ -f "$out" ]; then echo "  skip ${wl} (exists)"; continue; fi
    echo "  ${wl}"
    throttle
    $RAMULATOR "$CONFIG_DIR/DRAM-unlimited.cfg" --mode=cpu \
        --stats "$out" "$TRACE_DIR/${wl}" > "$RESULT_DIR/unlimited/${wl}.log" 2>&1 &
done

# ── Step 2: HMM experiments (4 policies × 4 DRAM sizes × 8 workloads) ────
echo "=== Launching HMM experiments ==="
for size in "${DRAM_SIZES[@]}"; do
    for policy in "${HMM_POLICIES[@]}"; do
        outdir="$RESULT_DIR/hmm-${size}/${policy}"
        mkdir -p "$outdir"
        for wl in "${WORKLOADS[@]}"; do
            out="${outdir}/${wl}.stats"
            if [ -f "$out" ]; then echo "  skip hmm-${size}/${policy}/${wl} (exists)"; continue; fi
            echo "  hmm-${size} / ${policy} / ${wl}"

            tmpconf=$(mktemp /tmp/hmm_XXXXXX.cfg)
            if [ "$policy" = "parl" ]; then
                sed -e "s/^policy=.*/policy=parl/" \
                    -e "s/^num_episodes=.*/num_episodes=${PARL_EPISODES}/" \
                    "$CONFIG_DIR/HMM-${size}.cfg" > "$tmpconf"
            else
                sed "s/^policy=.*/policy=${policy}/" "$CONFIG_DIR/HMM-${size}.cfg" > "$tmpconf"
            fi

            throttle
            ( $RAMULATOR "$tmpconf" --mode=cpu \
                --stats "$out" "$TRACE_DIR/${wl}" > "${outdir}/${wl}.log" 2>&1
              rm -f "$tmpconf" ) &
        done
    done
done

# ── Step 3: DRAM-limited baselines ────────────────────────────────────────
echo "=== Launching DRAM-limited baselines ==="
for size in "${DRAM_SIZES[@]}"; do
    outdir="$RESULT_DIR/dram-limited-${size}"
    mkdir -p "$outdir"
    for wl in "${WORKLOADS[@]}"; do
        out="${outdir}/${wl}.stats"
        if [ -f "$out" ]; then echo "  skip dram-limited-${size}/${wl} (exists)"; continue; fi
        echo "  dram-limited-${size} / ${wl}"
        throttle
        $RAMULATOR "$CONFIG_DIR/DRAM-limited-${size}.cfg" --mode=cpu \
            --stats "$out" "$TRACE_DIR/${wl}" > "${outdir}/${wl}.log" 2>&1 &
    done
done

# ── 等所有后台任务完成 ─────────────────────────────────────────────────────
echo ""
echo "=== Waiting for all jobs to finish... ==="
wait
echo "=== All done. Results in $RESULT_DIR ==="
