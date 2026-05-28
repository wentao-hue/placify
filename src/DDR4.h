#ifndef __DDR4_H
#define __DDR4_H

#include "DRAM.h"
#include "Request.h"
#include <vector>
#include <functional>

using namespace std;

namespace ramulator
{

class DDR4
{
public:
    static string standard_name;
    enum class Org;
    enum class Speed;
    DDR4(Org org, Speed speed);
    DDR4(const string& org_str, const string& speed_str);
    
    static map<string, enum Org> org_map;
    static map<string, enum Speed> speed_map;
    /* Level */
    enum class Level : int
    { 
        Channel, Rank, BankGroup, Bank, Row, Column, MAX
    };
    
    /***
     * Channel：逻辑上的总线接口（CPU侧控制器对应）
        Rank：内存条上的独立芯片组，通常一个 DIMM 上有多个 Rank
        BankGroup：DDR4 特有的 bank group
        Bank：存储块组，内部行列存储
        Row：逻辑行
        Column：逻辑列
     */
    static std::string level_str [int(Level::MAX)]; // 保存每个层次的名字

    /* Command */
    enum class Command : int
    { 
        ACT, PRE, PREA, 
        RD,  WR,  RDA,  WRA, 
        REF, PDE, PDX,  SRE, SRX, 
        MAX
    };

    string command_name[int(Command::MAX)] = {
        "ACT", "PRE", "PREA", 
        "RD",  "WR",  "RDA",  "WRA", 
        "REF", "PDE", "PDX",  "SRE", "SRX"
    };

    /**
     * ACT：Activate，打开一行
        PRE / PREA：Precharge / Precharge All，关闭行
        RD / WR：读写
        RDA / WRA：读写自动关闭
        REF：刷新
        PDE / PDX：Power-down
        SRE / SRX：Self-refresh
     */

    Level scope[int(Command::MAX)] = {
        Level::Row,    Level::Bank,   Level::Rank,   
        Level::Column, Level::Column, Level::Column, Level::Column,
        Level::Rank,   Level::Rank,   Level::Rank,   Level::Rank,   Level::Rank
    };

    bool is_opening(Command cmd) 
    {
        switch(int(cmd)) {
            case int(Command::ACT):
                return true;
            default:
                return false;
        }
    }

    bool is_accessing(Command cmd) 
    {
        switch(int(cmd)) {
            case int(Command::RD):
            case int(Command::WR):
            case int(Command::RDA):
            case int(Command::WRA):
                return true;
            default:
                return false;
        }
    }

    bool is_closing(Command cmd) 
    {
        switch(int(cmd)) {
            case int(Command::RDA):
            case int(Command::WRA):
            case int(Command::PRE):
            case int(Command::PREA):
                return true;
            default:
                return false;
        }
    }

    bool is_refreshing(Command cmd) 
    {
        switch(int(cmd)) {
            case int(Command::REF):
                return true;
            default:
                return false;
        }
    }

    /* State */
    enum class State : int
    {
        Opened, Closed, PowerUp, ActPowerDown, PrePowerDown, SelfRefresh, MAX
    } start[int(Level::MAX)] = {
        State::MAX, State::PowerUp, State::MAX, State::Closed, State::Closed, State::MAX
    };

    /**
     * 描述每个层次的初始状态（start[int(Level::MAX)]）：
        Row 初始 Closed
        Bank 初始 Closed
        Rank 初始 PowerUp
        Channel 无状态（MAX）
     */

    /* Translate */
    // 将高层 Request 类型（READ/WRITE/REFRESH 等）映射为 DDR4 的命令
    Command translate[int(Request::Type::MAX)] = {
        Command::RD,  Command::WR,
        Command::REF, Command::PDE, Command::SRE
    };
   
    /* Prereq */
    // 执行命令前需要先执行的命令（如访问 Row 前必须先 ACT）
    function<Command(DRAM<DDR4>*, Command cmd, int)> prereq[int(Level::MAX)][int(Command::MAX)];

    // SAUGATA: added function object container for row hit status
    /* Row hit */
    function<bool(DRAM<DDR4>*, Command cmd, int)> rowhit[int(Level::MAX)][int(Command::MAX)];
    function<bool(DRAM<DDR4>*, Command cmd, int)> rowopen[int(Level::MAX)][int(Command::MAX)];

    /* Timing */
    // 时序
    /**
     * 描述 DDR4 时序约束，如：
        CL（CAS Latency）
        RCD（Row-to-Column Delay）
        RP（Row Precharge）
        dist 表示命令间隔的目标层次，val 是周期数
     */
    struct TimingEntry
    {
        Command cmd;
        int dist;
        int val;
        bool sibling;
    }; 
    vector<TimingEntry> timing[int(Level::MAX)][int(Command::MAX)];

    /* Lambda */
    function<void(DRAM<DDR4>*, int)> lambda[int(Level::MAX)][int(Command::MAX)];

    /* Organization */
    enum class Org : int
    {
        DDR4_2Gb_x4,   DDR4_2Gb_x8,   DDR4_2Gb_x16,
        DDR4_4Gb_x4,   DDR4_4Gb_x8,   DDR4_4Gb_x16,
        DDR4_8Gb_x4,   DDR4_8Gb_x8,   DDR4_8Gb_x16,
        // HMM custom sizes: max_address = channel_width/8 * 4BG * 4banks * rows * 1024cols
        // After set_channel_number(1), set_rank_number(1):
        //   4MB  => rows=32,  8MB  => rows=64,  16MB => rows=128, 32MB => rows=256, 64MB => rows=512
        //   4GB  => rows=32768 (same die as DDR4_4Gb_x8)
        DDR4_HMM_4MB,
        DDR4_HMM_8MB,
        DDR4_HMM_16MB,
        DDR4_HMM_32MB,
        DDR4_HMM_64MB,
        DDR4_HMM_4GB,
        MAX
    };

    struct OrgEntry {
        int size;
        int dq;
        int count[int(Level::MAX)];
    } org_table[int(Org::MAX)] = {
        {2<<10,  4, {0, 0, 4, 4, 1<<15, 1<<10}}, {2<<10,  8, {0, 0, 4, 4, 1<<14, 1<<10}}, {2<<10, 16, {0, 0, 2, 4, 1<<14, 1<<10}},
        {4<<10,  4, {0, 0, 4, 4, 1<<16, 1<<10}}, {4<<10,  8, {0, 0, 4, 4, 1<<15, 1<<10}}, {4<<10, 16, {0, 0, 2, 4, 1<<15, 1<<10}},
        {8<<10,  4, {0, 0, 4, 4, 1<<17, 1<<10}}, {8<<10,  8, {0, 0, 4, 4, 1<<16, 1<<10}}, {8<<10, 16, {0, 0, 2, 4, 1<<16, 1<<10}},
        // HMM DRAM tiers (rows chosen to hit target capacity with 1ch/1rank/4BG/4banks/1024cols)
        {2<<10, 8, {0, 0, 4, 4,    32, 1<<10}},  // DDR4_HMM_4MB
        {2<<10, 8, {0, 0, 4, 4,    64, 1<<10}},  // DDR4_HMM_8MB
        {2<<10, 8, {0, 0, 4, 4,   128, 1<<10}},  // DDR4_HMM_16MB
        {2<<10, 8, {0, 0, 4, 4,   256, 1<<10}},  // DDR4_HMM_32MB
        {2<<10, 8, {0, 0, 4, 4,   512, 1<<10}},  // DDR4_HMM_64MB
        {4<<10, 8, {0, 0, 4, 4, 1<<15, 1<<10}},  // DDR4_HMM_4GB (SCM, = DDR4_4Gb_x8 die)
    }, org_entry;

    void set_channel_number(int channel);
    void set_rank_number(int rank);

    /* Speed */
    enum class Speed : int
    {
        DDR4_1600K, DDR4_1600L,
        DDR4_1866M, DDR4_1866N,
        DDR4_2133P, DDR4_2133R,
        DDR4_2400R, DDR4_2400U,
        DDR4_3200,
        // HMM timing presets (PARL paper Table 4, both at DDR4-2400 clock)
        DDR4_HMM_DRAM, // CL=18 RCD=18 RP=18 WR=18 CWL=12 FAW=26 RAS=39
        DDR4_HMM_SCM, // CL=66 RCD=66 RP=18 WR=180 CWL=12 FAW=104 RAS=66
        MAX
    };

    enum class RefreshMode : int
    {
        Refresh_1X,
        Refresh_2X,
        Refresh_4X,
        MAX
    } refresh_mode = RefreshMode::Refresh_1X;

    int prefetch_size = 8; // 8n prefetch DDR
    int channel_width = 64;

    struct SpeedEntry {
        int rate;
        double freq, tCK;
        int nBL, nCCDS, nCCDL, nRTRS;
        int nCL, nRCD, nRP, nCWL;
        int nRAS, nRC;
        int nRTP, nWTRS, nWTRL, nWR;
        int nRRDS, nRRDL, nFAW;
        int nRFC, nREFI;
        int nPD, nXP, nXPDLL; // XPDLL not found in DDR4??
        int nCKESR, nXS, nXSDLL; // nXSDLL TBD (nDLLK), nXS = (tRFC+10ns)/tCK
    } speed_table[int(Speed::MAX)] = {
        {1600, (400.0/3)*6, (3/0.4)/6, 4, 4, 5, 2, 11, 11, 11,  9, 28, 39, 6, 2, 6, 12, 0, 0, 0, 0, 0, 4, 5, 0, 5, 0, 0},
        {1600, (400.0/3)*6, (3/0.4)/6, 4, 4, 5, 2, 12, 12, 12,  9, 28, 40, 6, 2, 6, 12, 0, 0, 0, 0, 0, 4, 5, 0, 5, 0, 0},
        {1866, (400.0/3)*7, (3/0.4)/7, 4, 4, 5, 2, 13, 13, 13, 10, 32, 45, 7, 3, 7, 14, 0, 0, 0, 0, 0, 5, 6, 0, 6, 0, 0},
        {1866, (400.0/3)*7, (3/0.4)/7, 4, 4, 5, 2, 14, 14, 14, 10, 32, 46, 7, 3, 7, 14, 0, 0, 0, 0, 0, 5, 6, 0, 6, 0, 0},
        {2133, (400.0/3)*8, (3/0.4)/8, 4, 4, 6, 2, 15, 15, 15, 11, 36, 51, 8, 3, 8, 16, 0, 0, 0, 0, 0, 6, 7, 0, 7, 0, 0},
        {2133, (400.0/3)*8, (3/0.4)/8, 4, 4, 6, 2, 16, 16, 16, 11, 36, 52, 8, 3, 8, 16, 0, 0, 0, 0, 0, 6, 7, 0, 7, 0, 0},
        {2400, (400.0/3)*9, (3/0.4)/9, 4, 4, 6, 2, 16, 16, 16, 12, 39, 55, 9, 3, 9, 18, 0, 0, 0, 0, 0, 6, 8, 0, 7, 0, 0},
        {2400, (400.0/3)*9, (3/0.4)/9, 4, 4, 6, 2, 18, 18, 18, 12, 39, 57, 9, 3, 9, 18, 0, 0, 0, 0, 0, 6, 8, 0, 7, 0, 0},
        {3200, 1600, 0.625, prefetch_size/2/*DDR*/, 4,     10,   2,    22, 22,  22, 16,  56,  78, 12,  4,    12,   24, 8,    10,   40,  0,   0,    8,  10, 0,     8,     0,  0},
        //rate, freq, tCK,  nBL,           nCCDS  nCCDL nRTRS nCL nRCD nRP nCWL nRAS nRC nRTP nWTRS nWTRL nWR nRRDS nRRDL nFAW nRFC nREFI nPD nXP nXPDLL nCKESR nXS nXSDLL
        // HMM DRAM: DDR4-2400 clock, PARL paper Table 5 DRAM timing
        {2400, (400.0/3)*9, (3/0.4)/9, 4, 4, 6, 2, 18, 18, 18, 12, 39, 57, 9, 3, 9, 18, 0, 0, 26, 0, 0, 6, 8, 0, 7, 0, 0},
        // HMM SCM:  DDR4-2400 clock, PARL paper Table 5 SCM timing (nRC = nRAS+nRP = 66+18 = 84)
        {2400, (400.0/3)*9, (3/0.4)/9, 4, 4, 6, 2, 66, 66, 18, 12, 66, 84, 9, 3, 9,180, 0, 0,104, 0, 0, 6, 8, 0, 7, 0, 0}
    }, speed_entry;

    int read_latency;

private:
    void init_speed();
    void init_lambda();
    void init_prereq();
    void init_rowhit();  // SAUGATA: added function to check for row hits
    void init_rowopen();
    void init_timing();
};

} /*namespace ramulator*/

#endif /*__DDR4_H*/
