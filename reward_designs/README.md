# Reward Design Code Snapshots

This directory keeps both reward-design code snapshots on the `main` branch so
the submission can be reviewed without switching branches.

## Layout

- `old-reward/`: previous DQN reward design.
- `new-ema/`: EMA-pressure reward design used by the current root-level code.

Both snapshots include the reward-related source files, HMM configs, tuning
scripts, and run scripts needed to reproduce the corresponding design.

## Old Reward

The previous design used explicit per-request penalties:

```text
R = alpha / latency - beta * I_nvm_write - gamma * I_evict
```

The corresponding experiment outputs are under:

```text
experiment_results/reward_comparison/old-dqn/
```

## New EMA Reward

The current design uses an EMA-based DRAM pressure penalty:

```text
R_t = alpha / L_t - beta * log(1 + E_t / (H_t + 1))
```

where `E_t` is the EMA of eviction events and `H_t` is the EMA of accesses
served by DRAM.

The corresponding experiment outputs are under:

```text
experiment_results/reward_comparison/new-ema/
```

For the direct old-vs-new comparison, see:

```text
experiment_results/reward_comparison/summary.csv
```
