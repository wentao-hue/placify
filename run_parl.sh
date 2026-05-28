#!/bin/bash
# 单独跑 PARL 策略（4 sizes × 8 workloads = 32 个实例）
# 用法: ./run_parl.sh
# 输出: results/hmm-<size>/parl/<workload>.stats

RAMULATOR="./ramulator"
TRACE_DIR="../cputraces"
RESULT_DIR="./results"
CONFIG_DIR="./configs"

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

# 用一半核，避免 IO 争抢（32 个实例已经足够并行）
MAX_JOBS=32

throttle() {
    while [ "$(jobs -rp | wc -l)" -ge "$MAX_JOBS" ]; do
        wait -n 2>/dev/null || sleep 1
    done
}

# ── 编译检查 ──────────────────────────────────────────────────────────────
if [ ! -f "$RAMULATOR" ]; then
    echo "=== Building ramulator ==="
    make -j$(nproc) ramulator || { echo "Build failed"; exit 1; }
fi

# ── 跑 PARL ───────────────────────────────────────────────────────────────
echo "=== Launching PARL experiments (400 episodes each) ==="
echo "    $(date)"

total=0
skipped=0
launched=0

for size in "${DRAM_SIZES[@]}"; do
    outdir="$RESULT_DIR/hmm-${size}/parl"
    mkdir -p "$outdir"

    for wl in "${WORKLOADS[@]}"; do
        out="${outdir}/${wl}.stats"
        ((total++))

        if [ -f "$out" ]; then
            echo "  skip hmm-${size}/parl/${wl} (exists)"
            ((skipped++))
            continue
        fi

        echo "  launch hmm-${size}/parl/${wl}"

        # 每个实例用独立的 tmpconf，注入 policy=parl（防止 config 默认值不对）
        tmpconf=$(mktemp /tmp/parl_XXXXXX)
        sed "s/^policy=.*/policy=parl/" "$CONFIG_DIR/HMM-${size}.cfg" > "$tmpconf"

        throttle
        (
            $RAMULATOR "$tmpconf" --mode=cpu \
                --stats "$out" \
                "$TRACE_DIR/${wl}" \
                > "${outdir}/${wl}.log" 2>&1
            rm -f "$tmpconf"
            echo "  done  hmm-${size}/parl/${wl}"
        ) &
        ((launched++))
    done
done

echo ""
echo "=== Summary ==="
echo "  Total:    $total"
echo "  Skipped:  $skipped"
echo "  Launched: $launched"
echo ""
echo "=== Waiting for all PARL jobs to finish... ==="
wait
echo "=== All done. $(date) ==="

# ── 完成后统计结果 ────────────────────────────────────────────────────────
echo ""
echo "=== Results check ==="
done_count=$(find "$RESULT_DIR"/hmm-*/parl -name "*.stats" 2>/dev/null | wc -l)
echo "  PARL .stats files: ${done_count} / 32"

if [ "$done_count" -eq 32 ]; then
    echo "  All PARL experiments complete!"
else
    missing=$((32 - done_count))
    echo "  WARNING: $missing files missing. Check logs:"
    for size in "${DRAM_SIZES[@]}"; do
        for wl in "${WORKLOADS[@]}"; do
            out="$RESULT_DIR/hmm-${size}/parl/${wl}.stats"
            if [ ! -f "$out" ]; then
                echo "    MISSING: hmm-${size}/parl/${wl}"
            fi
        done
    done
fi
