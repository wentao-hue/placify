#ifndef __PARL_AGENT_H
#define __PARL_AGENT_H

/*
 * PARLAgent — Q-table RL agent for HMM initial page placement.
 * Implements PARL paper (Karimov et al., JSA 2025) §4.
 *
 * State vector (14 bits = up to 16384 states, Table 2):
 *   bit  0     : request type          1 bit   (0=read, 1=write)
 *   bits 1–2   : non-memory instrs     2 bits  (4 bins)
 *   bits 3–5   : free DRAM capacity    3 bits  (8 bins, ~6 used)
 *   bits 6–8   : free SCM  capacity    3 bits  (8 bins)
 *   bits 9–10  : DRAM queue depth      2 bits  (3 bins)
 *   bits 11–12 : SCM  queue depth      2 bits  (3 bins)
 *   bit  13    : page fault flag       1 bit
 *
 * Actions: 0 = DRAM, 1 = SCM
 *
 * Q-update (eq.2): Q(s,a) += α[r + γ·max Q(s') − Q(s,a)]
 * Reward   (eq.1): 1/latency  or  1/latency − 1 on page fault
 *
 * Hyper-params (§5.2): α=0.1, γ=0.99, ε_decay=0.01/episode
 */

#include <unordered_map>
#include <algorithm>
#include <cstdlib>
#include <climits>
#include <cstring>

namespace ramulator {

// -----------------------------------------------------------------------
// State observed by the agent at each placement decision.
// Populated by HMMMemory::send() from live controller/page-table data.
// -----------------------------------------------------------------------
struct PARLState {
    int  req_type;    // 0 = READ, 1 = WRITE
    long bubble_cnt;  // non-memory instructions before this request (0 for DRAM traces)
    long free_dram;   // free pages remaining in DRAM
    long total_dram;  // total DRAM pages
    long free_scm;    // free pages remaining in SCM
    long total_scm;   // total SCM pages
    int  dram_queue;  // pending requests in DRAM controller (readq+actq+pending)
    int  scm_queue;   // pending requests in SCM  controller
    bool page_fault;  // whether this request triggered a page fault
};

// -----------------------------------------------------------------------
class PARLAgent {
public:
    // State / action sizes
    static const int STATE_BITS = 14;
    static const int STATE_SIZE = 1 << STATE_BITS;  // 16384
    static const int N_ACTIONS  = 2;                // 0=DRAM, 1=SCM

    // Hyper-parameters (PARL §5.2)
    float alpha          = 0.1f;   // learning rate
    float gamma          = 0.99f;  // discount factor
    float epsilon        = 1.0f;   // current exploration rate
    float epsilon_decay  = 0.01f;  // linear decrement per episode (paper §5.2)

    // Q-table: Q[encoded_state][action], zero-initialised
    float Q[STATE_SIZE][N_ACTIONS] = {};

    // Best checkpoint snapshot
    float best_Q[STATE_SIZE][N_ACTIONS] = {};
    long  best_cycles   = LONG_MAX;
    int   best_episode  = -1;
    bool  has_snapshot  = false;

    // Pending triplets: vaddr → {state_at_decision, action_taken}
    struct Triplet { int state; int action; };
    std::unordered_map<long, Triplet> pending;

    // Counters
    long total_decisions = 0;
    long dram_decisions  = 0;
    long scm_decisions   = 0;
    long q_updates       = 0;
    int  episodes        = 0;

    // ----------------------------------------------------------------
    // Encode a PARLState into a 14-bit integer.
    // ----------------------------------------------------------------
    int encode(const PARLState& s) const {
        int code = 0;

        // bit 0 — request type
        code |= (s.req_type & 1);

        // bits 1–2 — non-memory instruction count (4 bins)
        //   0 = 0 instrs (memory-bound burst)
        //   1 = 1–10
        //   2 = 11–100
        //   3 = > 100 (compute-bound)
        int bbin = (s.bubble_cnt == 0)   ? 0 :
                   (s.bubble_cnt <= 10)  ? 1 :
                   (s.bubble_cnt <= 100) ? 2 : 3;
        code |= (bbin & 3) << 1;

        // bits 3–5 — free DRAM fraction (8 equal-width bins → 3 bits)
        code |= (capacity_bin(s.free_dram, s.total_dram) & 7) << 3;

        // bits 6–8 — free SCM fraction (8 bins → 3 bits)
        code |= (capacity_bin(s.free_scm, s.total_scm) & 7) << 6;

        // bits 9–10 — DRAM queue depth (3 bins → 2 bits)
        code |= (queue_bin(s.dram_queue) & 3) << 9;

        // bits 11–12 — SCM queue depth (3 bins → 2 bits)
        code |= (queue_bin(s.scm_queue) & 3) << 11;

        // bit 13 — page fault
        code |= (s.page_fault ? 1 : 0) << 13;

        return code & (STATE_SIZE - 1);
    }

    // ----------------------------------------------------------------
    // Epsilon-greedy action selection.
    // Records (state, action) in pending map keyed by virtual address.
    // ----------------------------------------------------------------
    int decide(long vaddr, const PARLState& s) {
        ++total_decisions;
        int state = encode(s);
        int action;

        if ((float)std::rand() / (float)RAND_MAX < epsilon) {
            action = std::rand() % N_ACTIONS;          // explore
        } else {
            action = (Q[state][0] >= Q[state][1]) ? 0 : 1;  // exploit
        }

        pending[vaddr] = {state, action}; // request尚未完成 记录当前上下文 Q(s_t,a_t) update
        if (action == 0) ++dram_decisions; else ++scm_decisions;
        return action;
    }

    // ----------------------------------------------------------------
    // Called when a request completes.
    // Looks up the stored (state, action), computes reward, updates Q.
    // ----------------------------------------------------------------
    // Reward 超参（RL-APP 风格，需实验调整）
    float reward_alpha = 100.0f;  // 延迟奖励权重（使 α/L_DRAM ≈ 1.0）
    float reward_beta  = 0.5f;    // NVM 写惩罚权重
    float reward_gamma = 1.0f;    // 驱逐惩罚权重

    void complete(long vaddr, long latency,
                  bool fault, bool evicted, const PARLState& next_s) {
        auto it = pending.find(vaddr);
        if (it == pending.end()) return;

        const int s_t = it->second.state;
        const int a_t = it->second.action;
        pending.erase(it);

        // Reward — RL-APP 风格
        // R = α*(1/L) - β*I_nvm_w - γ*I_evict
        float reward = (latency > 0) ? reward_alpha / float(latency) : 0.0f;
        // I_nvm_w：写请求放到了 SCM（action=1, WRITE）
        if (a_t == 1 && next_s.req_type == 1)
            reward -= reward_beta;
        // I_evict：本次决策触发了 DRAM 驱逐
        if (evicted)
            reward -= reward_gamma;
        // 页错误额外惩罚（保留 PARL 原设计）
        if (fault)
            reward -= 1.0f;

        // Max Q-value of next state
        const int s_t1  = encode(next_s);
        float max_q_next = std::max(Q[s_t1][0], Q[s_t1][1]);

        // Bellman update — PARL eq.(2)
        Q[s_t][a_t] += alpha * (reward + gamma * (max_q_next - Q[s_t][a_t]));
        ++q_updates;
    }

    // ----------------------------------------------------------------
    // Call at the end of each simulation episode to decay epsilon.
    // ----------------------------------------------------------------
    void new_episode() {
        ++episodes;
        epsilon = std::max(0.0f, epsilon - epsilon_decay);  // linear decay, paper §5.2
    }

    float get_epsilon()  const { return epsilon;  }
    int   get_episodes() const { return episodes; }

    // 保存当前 Q 表为最优快照
    void snapshot_qtable(long cycles) {
        memcpy(best_Q, Q, sizeof(Q));
        best_cycles  = cycles;
        best_episode = episodes;
        has_snapshot = true;
        printf("  [CKPT ep%d] new best cycles=%ld\n", episodes, cycles);
    }

    // 把最优快照恢复到 Q 表（用于最终评估）
    void restore_best_qtable() {
        if (has_snapshot) {
            memcpy(Q, best_Q, sizeof(Q));
            printf("  [CKPT] restored best Q-table from ep%d (cycles=%ld)\n",
                   best_episode, best_cycles);
        }
    }

    // 清空 pending map（eval 和训练 episode 之间调用）
    void clear_pending() { pending.clear(); }

    // new added
    void print_qtable_summary() const {
        int dram_preferred = 0;  // Q[s][0] > Q[s][1]
        int scm_preferred  = 0;  // Q[s][1] > Q[s][0]
        int unvisited      = 0;  // 两个都是0，从没访问过

        float max_dram_q = 0, max_scm_q = 0;

        for (int s = 0; s < STATE_SIZE; s++) {
            if (Q[s][0] == 0 && Q[s][1] == 0) {
                unvisited++;
            } else if (Q[s][0] >= Q[s][1]) {
                dram_preferred++;
                max_dram_q = std::max(max_dram_q, Q[s][0]);
            } else {
                scm_preferred++;
                max_scm_q = std::max(max_scm_q, Q[s][1]);
            }
        }

        printf("\n=== Q-Table Summary ===\n");
        printf("  状态总数       : %d\n", STATE_SIZE);
        printf("  未访问状态     : %d\n", unvisited);
        printf("  偏好DRAM的状态 : %d\n", dram_preferred);
        printf("  偏好SCM的状态  : %d\n", scm_preferred);
        printf("  最大DRAM Q值   : %.6f\n", max_dram_q);
        printf("  最大SCM  Q值   : %.6f\n", max_scm_q);
    }


    // 保存 Q 表到文件
    void save_qtable(const char* filename) const {
    FILE* f = fopen(filename, "wb");
    if (!f) { printf("ERROR: cannot save qtable to %s\n", filename); return; }
    fwrite(Q, sizeof(Q), 1, f);
    fclose(f);
    printf("Q-table saved to %s\n", filename);
    }

    // 从文件加载 Q 表
    bool load_qtable(const char* filename) {
        FILE* f = fopen(filename, "rb");
        if (!f) { 
            printf("INFO: no qtable file %s, starting fresh\n", filename); 
            return false; 
        }
        fread(Q, sizeof(Q), 1, f);
        // ❌ 不要加载 epsilon 和 episodes
        // fread(&epsilon, sizeof(epsilon), 1, f);
        // fread(&episodes, sizeof(episodes), 1, f);
        fclose(f);
        printf("Q-table loaded from %s\n", filename);
        return true;
    }
private:
    // Map free/total ratio into 0–5 bin (6 equal-width bands, ~16.7% each)
    // Paper Table 2: "free mem. capacity: 6 bins, 3 bits per device"
    static int capacity_bin(long free_pages, long total_pages) {
        if (total_pages <= 0) return 5;
        float ratio = float(free_pages) / float(total_pages);
        return std::min(5, int(ratio * 6.0f));
    }

    // Map queue depth into 0–2 bin (3 bins, 2 bits)
    //   0 = idle (0 requests)
    //   1 = moderate (1–16)
    //   2 = busy (> 16)
    static int queue_bin(int depth) {
        if (depth == 0)  return 0;
        if (depth <= 16) return 1;
        return 2;
    }
};

} // namespace ramulator
#endif // __PARL_AGENT_H