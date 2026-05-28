#!/usr/bin/env python3
"""
Generate reward parameter fine-sweep configs.

Fix all RL hyperparameters at Phase-1 best values.
Sweep reward_beta and reward_gamma_r from 0.0 to 0.1, step 0.01.

Fixed (Phase-1 best):
  lr           = 1e-4
  gamma        = 0.9
  batch_size   = 32
  buf_capacity = 5000
  reward_alpha = 10.0

Swept:
  reward_beta    ∈ {0.00, 0.01, ..., 0.10}  (11 values)
  reward_gamma_r ∈ {0.00, 0.01, ..., 0.10}  (11 values)

Total: 11 × 11 = 121 experiments

Output: configs/reward_sweep/rs_<id>.cfg
        configs/reward_sweep/manifest.csv
"""

import os, csv

OUT_DIR = "configs/reward_sweep"
os.makedirs(OUT_DIR, exist_ok=True)

# ── Fixed hyperparameters (Phase-1 best) ──────────────────────────────────────
FIXED = {
    "lr"           : "1e-4",
    "gamma"        : "0.9",
    "batch_size"   : "32",
    "buf_capacity" : "5000",
    "reward_alpha" : "10.0",
}

# ── Sweep range ────────────────────────────────────────────────────────────────
BETAS   = [round(i * 0.01, 2) for i in range(11)]   # 0.00 ~ 0.10
GAMMAS  = [round(i * 0.01, 2) for i in range(11)]   # 0.00 ~ 0.10

# ── Generate configs ──────────────────────────────────────────────────────────
manifest_rows = []
idx = 0

for beta in BETAS:
    for gamma_r in GAMMAS:
        cfg_text = f"""\
standard = HMM
channels = 1
ranks = 1

dram_org = DDR4_HMM_32MB
scm_org = DDR4_HMM_4GB

record_cmd_trace = off
print_cmd_trace = off

cpu_tick = 8
mem_tick = 3
early_exit = on
expected_limit_insts = 200000000
warmup_insts = 0
cache = no
translation = None

policy = dqn
num_episodes = 100

# Fixed (Phase-1 best)
lr           = {FIXED['lr']}
gamma        = {FIXED['gamma']}
batch_size   = {FIXED['batch_size']}
buf_capacity = {FIXED['buf_capacity']}
reward_alpha = {FIXED['reward_alpha']}

# Swept
reward_beta  = {beta}
reward_gamma = {gamma_r}
"""
        cfg_path = f"{OUT_DIR}/rs_{idx:03d}.cfg"
        with open(cfg_path, "w") as f:
            f.write(cfg_text)

        manifest_rows.append({
            "id"            : idx,
            "reward_beta"   : beta,
            "reward_gamma_r": gamma_r,
        })

        print(f"  rs_{idx:03d}: β={beta:.2f}  γ_r={gamma_r:.2f}")
        idx += 1

manifest_path = f"{OUT_DIR}/manifest.csv"
with open(manifest_path, "w", newline="") as f:
    w = csv.DictWriter(f, fieldnames=["id", "reward_beta", "reward_gamma_r"])
    w.writeheader()
    w.writerows(manifest_rows)

print(f"\nGenerated {idx} configs → {OUT_DIR}/")
print(f"Manifest  → {manifest_path}")
print(f"\nFixed: lr={FIXED['lr']}  γ={FIXED['gamma']}  "
      f"batch={FIXED['batch_size']}  buf={FIXED['buf_capacity']}  α={FIXED['reward_alpha']}")
print(f"Swept: β ∈ {BETAS}")
print(f"       γ_r ∈ {GAMMAS}")
