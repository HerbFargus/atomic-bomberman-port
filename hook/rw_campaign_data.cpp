// bmport -- rewrites from campaign.c, the data half: the campaign stage table, read from a .CAM file (the name
// comes from the caller: campaign_choose's picker over *.CAM) and freed at exit. The stage flow (campaign_end,
// campaign_next_stage, ...) is not here.
//
// A .CAM file (C library "rt"): lines of at most 98 characters (fgets 0x63; a longer line is read as several).
// A stage is a line that starts with '-', then 'C' or 'c', and has exactly 9 commas:
//   -C,name,levelno,scheme,rovers,rover speed,ghosts,ghost speed,AIs,AI difficulty
// (the text between the "-C" and the first comma is ignored). Everything else is skipped. Read twice: the
// first pass counts the stages and allocates the table, the second fills it.
//
//   0x45e010 campaign_stages: CampaignStage[campaign_stage_count] (heap)
//   0x45e014 campaign_stage_count
//   0x45e018 the "campaign loaded" flag (1 after a load, 0 when the file didn't open)
#include "bmport.h"
#include "game_api.h"
#include "port.h"

// A stage record (0x70 bytes, mem_calloc'd)
#pragma pack(push, 1)
struct CampaignStage {
    char name[0x32];           // +0   strncpy 0x32 (not terminated when it fills it)
    uint8_t pad0[2];           // +32
    int32_t levelno;           // +34
    char scheme[0x1e];         // +38  strncpy 0x1e (not terminated when it fills it)
    uint8_t pad1[2];           // +56
    int32_t rovers;            // +58
    int32_t rover_speed;       // +5c
    int32_t ghosts;            // +60
    int32_t ghost_speed;       // +64
    int32_t ais;               // +68
    int32_t ai_difficulty;     // +6c
};
#pragma pack(pop)
static_assert(sizeof(CampaignStage) == 0x70, "CampaignStage");

#define campaign_stages      G(CampaignStage*, 0x45e010)
#define campaign_stage_count G(int32_t, 0x45e014)
#define campaign_loaded      G(int32_t, 0x45e018)

namespace {

inline uint32_t u(const void* p) { return (uint32_t)p; }
const uint32_t k_campaign_c = 0x458004;     // "campaign.c" (the allocator's file tag)
const uint32_t k_eof = 0x10;                // FILE._flag's end-of-file bit (FILE +0xc)

bool at_eof(uint32_t fp) { return (*(uint8_t*)(fp + 0xc) & k_eof) != 0; }
uint32_t atoi_(uint32_t s) { return watcall(game::atoi_addr, s); }

// ---- campaign_free_list ------------------------------------------------------------------------------------------
// Frees the table and clears the pointer (the count is kept). No table: nothing, and EAX is the caller's.
uint32_t campaign_free_list_(uint32_t eax_in) {
    if (!campaign_stages) return eax_in;
    const uint32_t r = watcall(game::mem_free_addr, u(campaign_stages), k_campaign_c, 0x2f);
    campaign_stages = 0;
    return r;
}

// ---- campaign_shutdown / campaign_init -----------------------------------------------------------------------------
// The exit handler: campaign_free_list (its EAX, the caller's EAX handed on)
uint32_t campaign_shutdown_(uint32_t eax_in) { return watcall(game::campaign_free_list_addr, eax_in); }
// Registers campaign_shutdown; the result is misc_register_deinit's
uint32_t campaign_init_() { return watcall(game::misc_register_deinit_addr, game::campaign_shutdown_addr); }

// ---- campaign_load -------------------------------------------------------------------------------------------------
// The old table freed, `name` opened ("rt"). Each pass rewinds and counts from 0; a line is read into a buffer
// whose first byte is cleared first, cut at its '\n', and split at up to 40 commas (each comma becomes 0; the
// fields are the texts AFTER each comma). A stage line (see the top) fills record [count] in pass 2. Lines are
// read until the stream's EOF flag is set -- tested after each line, so a read error that never sets EOF loops
// forever. After pass 1: the count stored and the table mem_calloc'd (0x70 x count; not checked). Then the
// flag set to 1 and "Total of %u campaigns loaded." logged. Not opened: the flag 0 and "Couldn't open ..."
// logged. The result: gnw_debug_print's.
uint32_t campaign_load_(uint32_t name) {
    uint32_t fields[0x28];
    char line[0x64];
    watcall(game::campaign_free_list_addr);
    const uint32_t fp = watcall(game::fopen_addr, name, 0x45800f);         // "rt"
    if (!fp) {
        campaign_loaded = 0;
        const uint32_t args[2] = {0x458031, name};   // "Couldn't open campaign definition file '%s'.\n"
        return cdecl_call(game::gnw_debug_print_addr, 2, args);
    }
    for (int32_t pass = 1; pass <= 2; pass++) {
        int32_t count = 0;
        watcall(game::rewind_addr, fp);
        do {
            line[0] = 0;
            watcall(game::fgets_addr, u(line), 0x63, fp);
            if (line[0] == 0) continue;
            uint32_t p = watcall(game::strchr_addr, u(line), '\n');
            if (p) *(char*)p = 0;
            p = u(line);
            int32_t n;
            for (n = 0; n < 0x28; n++) {
                fields[n] = watcall(game::strchr_addr, p, ',');
                if (!fields[n]) break;
                *(char*)fields[n] = 0;
                fields[n]++;
                p = fields[n];
            }
            if (line[0] != '-') continue;
            if (watcall(game::toupper_addr, (uint8_t)line[1]) != 'C') continue;
            if (n != 9) continue;
            if (pass == 2) {
                CampaignStage* const s = &campaign_stages[count];
                watcall(game::strncpy_addr, u(s->name), fields[0], 0x32);
                s->levelno = (int32_t)atoi_(fields[1]);
                watcall(game::strncpy_addr, u(s->scheme), fields[2], 0x1e);
                s->rovers = (int32_t)atoi_(fields[3]);
                s->rover_speed = (int32_t)atoi_(fields[4]);
                s->ghosts = (int32_t)atoi_(fields[5]);
                s->ghost_speed = (int32_t)atoi_(fields[6]);
                s->ais = (int32_t)atoi_(fields[7]);
                s->ai_difficulty = (int32_t)atoi_(fields[8]);
            }
            count++;
        } while (!at_eof(fp));
        if (pass == 1) {
            campaign_stage_count = count;
            campaign_stages = (CampaignStage*)watcall(game::mem_calloc_addr, 0x70, (uint32_t)campaign_stage_count,
                                                      k_campaign_c, 0x81);
        }
    }
    watcall(game::fclose_addr, fp);
    campaign_loaded = 1;
    const uint32_t args[2] = {0x458012, (uint32_t)campaign_stage_count};   // "Total of %u campaigns loaded.\n"
    return cdecl_call(game::gnw_debug_print_addr, 2, args);
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(free_list) { return campaign_free_list_(a.eax); }
ADAPTER(shutdown) { return campaign_shutdown_(a.eax); }
ADAPTER(init) { (void)a; return campaign_init_(); }
ADAPTER(load) { return campaign_load_(a.eax); }

}  // namespace

int heap_footprint(const WatcomArgs&, PortRegion* r, int max);
static int fp_heap(const WatcomArgs& a, PortRegion* r, int max) { return heap_footprint(a, r, max); }

// (the table lives in the heap; the .CAM file goes through the C library and is replayed in shadow checks;
// init registers an exit handler, so it isn't shadowed)
PORT_FN(campaign_free_list, free_list_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_shutdown, shutdown_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_init, init_in, 0, fp_heap, PORT_NO_SHADOW, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(campaign_load, load_in, 0, fp_heap, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
