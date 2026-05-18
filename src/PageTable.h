#ifndef __PAGE_TABLE_H
#define __PAGE_TABLE_H

#include <unordered_map>
#include <cstdint>

namespace ramulator {

static const int    PAGE_SIZE  = 4096;
static const long   PAGE_SHIFT = 12;

struct PageTableEntry {
    long physical_addr;
    int  device;  // 0 = DRAM, 1 = SCM
};

class PageTable {
public:
    const long dram_capacity;
    const long scm_capacity;

private:
    std::unordered_map<long, PageTableEntry> table;

    long dram_alloc_ptr = 0;  // next free DRAM page index (× PAGE_SIZE = byte offset)
    long scm_alloc_ptr  = 0;

    long dram_total_pages() const { return dram_capacity / PAGE_SIZE; }
    long scm_total_pages()  const { return scm_capacity  / PAGE_SIZE; }

public:
    PageTable(long dram_cap, long scm_cap)
        : dram_capacity(dram_cap), scm_capacity(scm_cap) {}

    bool exists(long vaddr) const {
        return table.count(vaddr >> PAGE_SHIFT) != 0;
    }

    // Assign vaddr to device.  Returns false on page fault (no space on device).
    bool map(long vaddr, int device) {
        long vpn = vaddr >> PAGE_SHIFT;
        if (table.count(vpn)) return true;

        PageTableEntry e;
        e.device = device;
        if (device == 0) {
            if (!dram_has_space()) return false;
            e.physical_addr = dram_alloc_ptr++ * PAGE_SIZE;
        } else {
            if (!scm_has_space()) return false;
            e.physical_addr = scm_alloc_ptr++  * PAGE_SIZE;
        }
        table[vpn] = e;
        return true;
    }

    int  get_device  (long vaddr) const { return table.at(vaddr >> PAGE_SHIFT).device;        }
    long get_physical(long vaddr) const { return table.at(vaddr >> PAGE_SHIFT).physical_addr; }

    bool  dram_has_space() const { return dram_alloc_ptr < dram_total_pages(); }
    bool  scm_has_space()  const { return scm_alloc_ptr  < scm_total_pages();  }

    long  get_free_dram_pages() const { return dram_total_pages() - dram_alloc_ptr; }
    long  get_free_scm_pages()  const { return scm_total_pages()  - scm_alloc_ptr;  }

    float get_dram_utilization() const {
        long total = dram_total_pages();
        return total ? float(dram_alloc_ptr) / total : 0.0f;
    }
    float get_scm_utilization() const {
        long total = scm_total_pages();
        return total ? float(scm_alloc_ptr) / total : 0.0f;
    }
};

} // namespace ramulator

#endif // __PAGE_TABLE_H
