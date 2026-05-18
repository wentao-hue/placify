#ifndef __HMM_MEMORY_H
#define __HMM_MEMORY_H

/*
 * HMMMemory — Hybrid Main Memory (DRAM + SCM) for the PARL paper.
 *
 * Wraps two independent Controller<DDR4> instances, one for DRAM and one for
 * SCM.  Implements MemoryBase so it can be dropped into Ramulator's main loop
 * in place of Memory<DDR4>.
 *
 * Page placement decisions are delegated to an external PARL agent via two
 * std::function callbacks:
 *   parl_decide  — called on first access; returns 0 (DRAM) or 1 (SCM).
 *   parl_update  — called when a request completes with (latency, page_fault, next_state).
 *
 * Typical construction via HMMMemory::create():
 *
 *   auto* hmm = HMMMemory::create(
 *       configs,
 *       DDR4::Org::DDR4_HMM_16MB, DDR4::Speed::DDR4_HMM_DRAM,
 *       DDR4::Org::DDR4_HMM_4GB,  DDR4::Speed::DDR4_HMM_SCM,
 *       parl_decide_fn, parl_update_fn);
 */

#include "Memory.h"
#include "Controller.h"
#include "DDR4.h"
#include "DRAM.h"
#include "PageTable.h"
#include "Config.h"

#include <vector>
#include <functional>
#include <cassert>
#include <cmath>

namespace ramulator {

// Delay injected for page faults (memory clock cycles, PARL paper §5.1.2)
static const int PAGE_FAULT_DELAY = 2000;

// State visible to the PARL agent at each placement decision.
struct PARLState {
    long  vaddr;
    int   req_type;    // int(Request::Type::READ) or WRITE
    float dram_util;   // DRAM utilisation [0,1]
    float scm_util;    // SCM utilisation  [0,1]
    int   coreid;
};

// -------------------------------------------------------------------------
class HMMMemory : public MemoryBase {
public:
    // ---- Construction / destruction ------------------------------------

    // Primary constructor: takes ownership of the two controllers.
    // dram_cap / scm_cap are the usable byte capacities exposed to the PageTable.
    HMMMemory(Controller<DDR4>* dram_c,
              Controller<DDR4>* scm_c,
              long dram_cap,
              long scm_cap,
              std::function<int(const PARLState&)>              decide_fn,
              std::function<void(long, bool, const PARLState&)> update_fn)
        : dram_ctrl(dram_c),
          scm_ctrl(scm_c),
          page_table(dram_cap, scm_cap),
          parl_decide(decide_fn),
          parl_update(update_fn)
    {
        init_addr_bits(dram_ctrl->channel->spec, dram_addr_bits, dram_tx_bits);
        init_addr_bits(scm_ctrl->channel->spec,  scm_addr_bits,  scm_tx_bits);
    }

    ~HMMMemory() override {
        delete dram_ctrl;
        delete scm_ctrl;
        // DDR4 specs and DRAM<DDR4> channels are deleted by the controllers.
    }

    // Convenience factory: builds the full DRAM and SCM channels + controllers.
    static HMMMemory* create(
            const Config&  configs,
            DDR4::Org      dram_org,
            DDR4::Speed    dram_speed,
            DDR4::Org      scm_org,
            DDR4::Speed    scm_speed,
            std::function<int(const PARLState&)>              decide_fn = nullptr,
            std::function<void(long, bool, const PARLState&)> update_fn = nullptr)
    {
        auto* dram_spec = make_spec(dram_org, dram_speed, 1, 1);
        auto* scm_spec  = make_spec(scm_org,  scm_speed,  1, 1);

        long dram_cap = compute_capacity(dram_spec);
        long scm_cap  = compute_capacity(scm_spec);

        auto* dram_chan = new DRAM<DDR4>(dram_spec, DDR4::Level::Channel);
        auto* scm_chan  = new DRAM<DDR4>(scm_spec,  DDR4::Level::Channel);

        auto* dram_ctrl = new Controller<DDR4>(configs, dram_chan);
        auto* scm_ctrl  = new Controller<DDR4>(configs, scm_chan);

        return new HMMMemory(dram_ctrl, scm_ctrl, dram_cap, scm_cap,
                             decide_fn, update_fn);
    }

    // ---- MemoryBase interface ------------------------------------------

    double clk_ns() override {
        return dram_ctrl->channel->spec->speed_entry.tCK;
    }

    void tick() override {
        ++num_cycles;
        dram_ctrl->tick();
        scm_ctrl->tick();
    }

    bool send(Request req) override {
        ++total_requests;
        const long vaddr = req.addr;

        bool is_page_fault = false;
        if (!page_table.exists(vaddr)) {
            is_page_fault = place_page(req, vaddr);
        }

        const int  dev   = page_table.get_device(vaddr);
        const long paddr = page_table.get_physical(vaddr);

        // Build device-local addr_vec.
        if (dev == 0)
            translate_addr(paddr, dram_addr_bits, dram_tx_bits, req.addr_vec);
        else
            translate_addr(paddr, scm_addr_bits,  scm_tx_bits,  req.addr_vec);

        // Wrap callback so PARL sees latency + page-fault status on completion.
        wrap_callback(req, vaddr, is_page_fault);

        // Enqueue into the target controller.
        Controller<DDR4>* ctrl = (dev == 0) ? dram_ctrl : scm_ctrl;
        bool enqueued = ctrl->enqueue(req);
        if (!enqueued) return false;

        // Inject page-fault delay into arrive time now that the controller has
        // stamped it (Controller::enqueue sets req.arrive = clk).
        if (is_page_fault)
            inject_fault_delay(ctrl, req.addr, req.type);

        if (dev == 0) ++dram_requests; else ++scm_requests;
        return true;
    }

    int pending_requests() override {
        return queue_depth(dram_ctrl) + queue_depth(scm_ctrl);
    }

    void finish(void) override {
        dram_ctrl->finish(dram_requests, num_cycles);
        scm_ctrl->finish(scm_requests,  num_cycles);
    }

    // Identity mapping: page placement is handled inside send().
    long page_allocator(long addr, int /*coreid*/) override { return addr; }

    void record_core(int coreid) override {
        dram_ctrl->record_core(coreid);
        scm_ctrl->record_core(coreid);
    }

    void set_high_writeq_watermark(const float wm) override {
        dram_ctrl->set_high_writeq_watermark(wm);
        scm_ctrl->set_high_writeq_watermark(wm);
    }
    void set_low_writeq_watermark(const float wm) override {
        dram_ctrl->set_low_writeq_watermark(wm);
        scm_ctrl->set_low_writeq_watermark(wm);
    }

    // ---- Statistics accessors -----------------------------------------
    long get_total_requests() const { return total_requests;  }
    long get_dram_requests()  const { return dram_requests;   }
    long get_scm_requests()   const { return scm_requests;    }
    long get_page_faults()    const { return page_faults;     }
    long get_num_cycles()     const { return num_cycles;      }

    // Direct access to underlying controllers for external stat collection.
    Controller<DDR4>* dram_controller() const { return dram_ctrl; }
    Controller<DDR4>* scm_controller()  const { return scm_ctrl;  }

private:
    // ---- Members -------------------------------------------------------
    Controller<DDR4>* dram_ctrl;
    Controller<DDR4>* scm_ctrl;
    PageTable         page_table;

    std::vector<int> dram_addr_bits, scm_addr_bits;
    int              dram_tx_bits,   scm_tx_bits;

    std::function<int(const PARLState&)>              parl_decide;
    std::function<void(long, bool, const PARLState&)> parl_update;

    long total_requests = 0;
    long dram_requests  = 0;
    long scm_requests   = 0;
    long page_faults    = 0;
    long num_cycles     = 0;

    // ---- Helpers -------------------------------------------------------

    // Decide device for a new virtual page, map it, return true on page fault.
    bool place_page(const Request& req, long vaddr) {
        PARLState state;
        state.vaddr     = vaddr;
        state.req_type  = int(req.type);
        state.dram_util = page_table.get_dram_utilization();
        state.scm_util  = page_table.get_scm_utilization();
        state.coreid    = req.coreid;

        int device = parl_decide ? parl_decide(state) : 1;  // default: SCM

        // Page fault: total memory exhausted.
        bool fault = !page_table.dram_has_space() && !page_table.scm_has_space();
        if (fault) {
            ++page_faults;
            device = 1;  // spill to SCM (eviction not modelled)
        } else if (device == 0 && !page_table.dram_has_space()) {
            device = 1;  // DRAM full, fall back to SCM
        } else if (device == 1 && !page_table.scm_has_space()) {
            device = 0;  // SCM full, fall back to DRAM
        }

        page_table.map(vaddr, device);
        return fault;
    }

    // Wrap req.callback so parl_update receives (latency, fault, next_state).
    void wrap_callback(Request& req, long vaddr, bool fault) {
        struct CBInfo {
            std::function<void(Request&)>                      orig;
            bool                                               fault;
            long                                               vaddr;
            int                                                coreid;
            PageTable*                                         pt;
            std::function<void(long, bool, const PARLState&)>  update;
        };
        CBInfo info{req.callback, fault, vaddr, req.coreid, &page_table, parl_update};

        req.callback = [info](Request& r) mutable {
            info.orig(r);
            if (info.update && r.depart > 0 && r.arrive > 0) {
                long latency = r.depart - r.arrive;
                // For PARL reward: fault shifts effective latency upward.
                // reward = 1/latency (normal) or 1/latency - 1 (fault).
                PARLState ns;
                ns.vaddr     = info.vaddr;
                ns.req_type  = int(r.type);
                ns.dram_util = info.pt->get_dram_utilization();
                ns.scm_util  = info.pt->get_scm_utilization();
                ns.coreid    = info.coreid;
                info.update(latency, info.fault, ns);
            }
        };
    }

    // After Controller::enqueue() stamps arrive = clk, add PAGE_FAULT_DELAY.
    // Iterates the relevant queue from the back (the request was just pushed).
    static void inject_fault_delay(Controller<DDR4>* ctrl,
                                   long               vaddr,
                                   Request::Type      type)
    {
        auto try_queue = [&](std::list<Request>& q) -> bool {
            for (auto it = q.rbegin(); it != q.rend(); ++it) {
                if (it->addr == vaddr) {
                    it->arrive += PAGE_FAULT_DELAY;
                    return true;
                }
            }
            return false;
        };
        auto try_deque = [&](std::deque<Request>& q) -> bool {
            for (auto it = q.rbegin(); it != q.rend(); ++it) {
                if (it->addr == vaddr) {
                    it->arrive += PAGE_FAULT_DELAY;
                    return true;
                }
            }
            return false;
        };

        if (type == Request::Type::READ) {
            if (try_queue(ctrl->readq.q))  return;
            if (try_deque(ctrl->pending))  return;  // shortcut path
        } else {
            if (try_queue(ctrl->writeq.q)) return;
        }
    }

    // ---- Address translation (mirrors Memory<DDR4>::send()) -----------

    static void init_addr_bits(DDR4* spec, std::vector<int>& bits, int& tx_bits) {
        const int levels = int(DDR4::Level::MAX);
        bits.resize(levels);
        int* sz = spec->org_entry.count;
        for (int i = 0; i < levels; ++i)
            bits[i] = calc_log2(sz[i]);
        bits[levels - 1] -= calc_log2(spec->prefetch_size);
        int tx = spec->prefetch_size * spec->channel_width / 8;
        tx_bits = calc_log2(tx);
    }

    // RoBaRaCoCh layout (Ramulator default).
    static void translate_addr(long paddr,
                                const std::vector<int>& bits,
                                int tx_bits,
                                std::vector<int>& addr_vec)
    {
        addr_vec.resize(bits.size());
        long addr = paddr;
        clear_lower_bits(addr, tx_bits);
        addr_vec[0]             = slice_lower_bits(addr, bits[0]);
        addr_vec[bits.size()-1] = slice_lower_bits(addr, bits[bits.size()-1]);
        for (int i = 1; i <= int(DDR4::Level::Row); ++i)
            addr_vec[i] = slice_lower_bits(addr, bits[i]);
    }

    // ---- Factory helpers -----------------------------------------------

    static DDR4* make_spec(DDR4::Org org, DDR4::Speed speed,
                            int channels, int ranks)
    {
        auto* spec = new DDR4(org, speed);
        spec->set_channel_number(channels);
        spec->set_rank_number(ranks);
        return spec;
    }

    static long compute_capacity(DDR4* spec) {
        long cap = spec->channel_width / 8;
        int* sz  = spec->org_entry.count;
        for (int i = 0; i < int(DDR4::Level::MAX); ++i)
            cap *= sz[i];
        return cap;
    }

    static int queue_depth(Controller<DDR4>* c) {
        return c->readq.size() + c->writeq.size() +
               c->otherq.size() + c->actq.size() +
               int(c->pending.size());
    }

    // ---- Bit-manipulation utilities (same as Memory<T>) ---------------
    static int calc_log2(int val) {
        int n = 0;
        while ((val >>= 1)) ++n;
        return n;
    }
    static int slice_lower_bits(long& addr, int bits) {
        if (bits == 0) return 0;
        int v  = addr & ((1 << bits) - 1);
        addr >>= bits;
        return v;
    }
    static void clear_lower_bits(long& addr, int bits) {
        addr >>= bits;
    }
};

} // namespace ramulator

#endif // __HMM_MEMORY_H
