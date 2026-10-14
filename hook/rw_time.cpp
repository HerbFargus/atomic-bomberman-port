// bmport -- stage 2.1f: the runtime's time: time, mktime, gmtime, the time zone (TZ, or the OS's) and its
// daylight rules.
//
//   struct tm: +0 sec  +4 min  +8 hour  +0xc mday  +0x10 mon  +0x14 year (-1900)  +0x18 wday  +0x1c yday
//              +0x20 isdst
//   0x45ccc8 timezone (seconds west of UTC)   0x45cccc the daylight bias   0x45ccd0 daylight (a DST zone)
//   0x45ccd4 / 0x45ccf3 the standard and daylight names (tzname[] at 0x45cd12)   0x45cd1a the OS cache bits
//   0x45cc80 / 0x45cca4 the daylight start and end rules: tm-like, +0x20 the kind (0 Mm.w.d with week at
//   +0xc, month at +0x10, weekday at +0x18; 1 Jn, no leap day; -1 n) with the day at +0x1c and the time of
//   day in sec/min/hour
//
// The month tables (0x45b70c, leap 0x45b726) are cumulative days, read as the original does.
#define _CRT_SECURE_NO_WARNINGS
#include "bmport.h"
#include "game_api.h"
#include "port.h"
#include <string.h>

namespace {

struct Tm { int32_t sec, min, hour, mday, mon, year, wday, yday, isdst; };
inline uint32_t u(const void* p) { return (uint32_t)p; }
const int16_t* const k_cum = (const int16_t*)0x45b70c;
const int16_t* const k_cum_leap = (const int16_t*)0x45b726;
int32_t& g_timezone = G(int32_t, 0x45ccc8);
int32_t& g_dst_bias = G(int32_t, 0x45cccc);
int32_t& g_daylight = G(int32_t, 0x45ccd0);
Tm* const k_rule_start = (Tm*)0x45cc80;
Tm* const k_rule_end = (Tm*)0x45cca4;

inline uint32_t leapyear(int32_t y) { return watcall(game::__leapyear_addr, (uint32_t)y); }
inline uint32_t month_days(int32_t mon, int32_t year) {
    const int16_t* t = leapyear(year + 1900) ? k_cum_leap : k_cum;
    return (uint32_t)(t[mon + 1] - t[mon]);
}

uint32_t leapyear_(int32_t y) {
    if (y & 3) return 0;
    if (y % 100) return 1;
    return y % 400 == 0;
}
uint32_t time_less_(const Tm* a, const Tm* b) {
    if (a->hour != b->hour) return a->hour < b->hour;
    if (a->min != b->min) return a->min < b->min;
    return a->sec < b->sec;
}
// __brktime: days since 1900 and seconds into a tm (less `offset` seconds); the month from day/31, one on
Tm* brktime_(uint32_t days, uint32_t secs, int32_t offset, Tm* tm) {
    if (secs < 43200 && offset > 0) {
        secs = secs + 86400 - (uint32_t)offset;
        days += secs / 86400 - 1;
    } else {
        secs -= (uint32_t)offset;
        days += secs / 86400;
    }
    uint32_t rem = secs % 86400;
    tm->hour = (int32_t)(rem / 3600);
    rem %= 3600;
    tm->min = (int32_t)(rem / 60);
    tm->sec = (int32_t)(rem % 60);
    uint32_t y = days / 366;
    uint32_t yd = days - y * 365;
    if (y) yd -= (y - 1) >> 2;
    for (uint32_t len; yd >= (len = leapyear((int32_t)y + 1900) + 365); ) { y++; yd -= len; }
    tm->year = (int32_t)y;
    tm->yday = (int32_t)yd;
    const int16_t* t = leapyear((int32_t)y + 1900) ? k_cum_leap : k_cum;
    uint32_t m = yd / 31;
    if (yd >= (uint32_t)t[m + 1]) m++;
    tm->mon = (int32_t)m;
    tm->mday = (int32_t)yd - t[m] + 1;
    tm->wday = (int32_t)((days + 1) % 7);
    return tm;
}
uint32_t mktime_(Tm* tm) {
    int32_t mon = tm->mon % 12;
    int32_t year = tm->year;
    if (year < (int32_t)0xf4fb7ea1) return 0xffffffff;
    year += tm->mon / 12;
    while (mon < 0) { year--; mon += 12; }
    if (year < 0) return 0xffffffff;
    const int16_t* t = leapyear(year + 1900) ? k_cum_leap : k_cum;
    int32_t days = year * 365 + ((year + 3) >> 2) + t[mon] + tm->mday - 1;
    if (year) days--;
    int32_t secs = tm->sec + (tm->min + tm->hour * 60) * 60;
    while (secs < 0) { days--; secs += 86400; }
    watcall(game::__brktime_addr, (uint32_t)days, (uint32_t)secs, 0, u(tm));
    watcall(game::tzset_addr);
    secs += g_timezone;
    if (tm->isdst < 0) watcall(game::__isindst_addr, u(tm));
    if (tm->isdst > 0) secs -= g_dst_bias;
    while (secs < 0) { days--; secs += 86400; }
    if (days < 25566) return 0xffffffff;
    if (days == 25566) {
        secs -= 86400;
        if (g_timezone <= 0 || secs < 0) return 0xffffffff;
        return (uint32_t)secs;
    }
    return (uint32_t)secs + (uint32_t)(days - 25567) * 86400u;
}
// GetLocalTime into a tm (no weekday or day of the year; isdst -1); the milliseconds
uint32_t getlocaltime_tm_(Tm* tm) {
    uint16_t st[8];
    ((void(__stdcall*)(void*))game::GetLocalTime_addr)(st);
    tm->year = st[0] - 1900;
    tm->mon = st[1] - 1;
    tm->mday = st[3];
    tm->hour = st[4];
    tm->min = st[5];
    tm->isdst = -1;
    tm->sec = st[6];
    return st[7];
}
uint32_t time_(uint32_t* t) {
    Tm tm;
    if ((int32_t)watcall(game::__getlocaltime_tm_addr, u(&tm)) >= 500) tm.sec++;
    uint32_t r = watcall(game::mktime_addr, u(&tm));
    if (t) *t = r;
    return r;
}
Tm* gmtime_r_(const uint32_t* t, Tm* tm) {
    tm->isdst = 0;
    return (Tm*)watcall(game::__brktime_addr, 25567, *t, 0, u(tm));
}

// ---- daylight rules ----------------------------------------------------------------------------------
// the day of the year a rule falls on in `year`
int32_t dst_rule_yday_(const Tm* rule, int32_t year) {
    if (rule->isdst == 1) return rule->yday - 1;
    if (rule->isdst != 0) return rule->yday;
    int32_t len = (int32_t)month_days(rule->mon, year);
    Tm first = {0, 0, 0, 1, rule->mon, year, 0, 0, 0};
    watcall(game::mktime_addr, u(&first));
    int32_t shift = (rule->wday - first.wday + 7) % 7;
    int32_t week;
    if (rule->mday == 5) week = shift + 1 + 28 > len ? 3 : 4;
    else week = rule->mday - 1;
    return first.yday + shift + week * 7;
}
uint32_t dst_rules_inverted_(const Tm* start, const Tm* end, int32_t year) {
    if (start->mon > end->mon) return 1;
    if (start->mon < end->mon) return 0;
    return (int32_t)watcall(game::__dst_rule_yday_addr, u(start), (uint32_t)year) >
           (int32_t)watcall(game::__dst_rule_yday_addr, u(end), (uint32_t)year);
}
// a Jn/n rule's day for tm's year (J skips the leap day)
int32_t rule_day(const Tm* rule, const Tm* tm) {
    int32_t d = rule->yday;
    if (rule->isdst == 1) {
        if (leapyear(tm->year + 1900) && d > k_cum[2]) d++;
        d--;
    }
    return d;
}
// __isindst: tm between the start rule and the end rule (inverted when they wrap the new year); sets
// tm->isdst
uint32_t isindst_(Tm* tm) {
    uint32_t in = 0;
    if (*G(const char*, 0x45cd16)) {
        uint32_t inv = watcall(game::__dst_rules_inverted_addr, u(k_rule_start), u(k_rule_end), (uint32_t)tm->year);
        const Tm* first = inv ? k_rule_end : k_rule_start;
        const Tm* second = inv ? k_rule_start : k_rule_end;
        int32_t len = (int32_t)month_days(tm->mon, tm->year);
        bool timed = false;
        // past the first rule?
        if (first->isdst == 0) {
            if (tm->mon > first->mon) in = 1;
            else if (tm->mon == first->mon) {
                int32_t a = tm->mday - (tm->wday + 7 - first->wday) % 7;
                int32_t b = tm->mday - 1 - (tm->wday + 6 - first->wday) % 7;
                if (first->mday == 5) {
                    if (len - 7 < a) { in = 1; if (len - 7 >= b) timed = true; }
                } else {
                    int32_t day = (first->mday - 1) * 7 + 1;
                    if (day <= a) { in = 1; if (day > b) timed = true; }
                }
            }
        } else {
            int32_t d = rule_day(first, tm);
            if (d <= tm->yday) { in = 1; if (d == tm->yday) timed = true; }
        }
        if (timed) in = !watcall(game::__time_less_addr, u(tm), u(first));
        if (!in) in = inv;
        else {
            // before the second?
            bool timed2 = false;
            if (second->isdst == 0) {
                if (tm->mon > second->mon) in = 0;
                else if (tm->mon == second->mon) {
                    int32_t a = tm->mday - (tm->wday + 7 - second->wday) % 7;
                    int32_t b = tm->mday - 1 - (tm->wday + 6 - second->wday) % 7;
                    in = 0;
                    if (second->mday == 5) {
                        if (len - 7 >= a) in = 1;
                        else if (b <= len - 7) timed2 = true;
                    } else {
                        int32_t day = (second->mday - 1) * 7 + 1;
                        if (day > a) in = 1;
                        else if (b < day) timed2 = true;
                    }
                }
            } else {
                int32_t d = rule_day(second, tm);
                if (d <= tm->yday) { in = 0; if (d == tm->yday) timed2 = true; }
            }
            if (timed2) in = watcall(game::__time_less_addr, u(tm), u(second));
            if (inv) in = inv - in;
        }
    }
    tm->isdst = (int32_t)in;
    return in;
}

// ---- the zone --------------------------------------------------------------------------------------
void set_tz_cache_(uint32_t on) {
    uint8_t& b = G(uint8_t, 0x45cd1a);
    b = (uint8_t)((b & ~1) | (~b & 1));             // (bit 0 turned over, as the original's bit-field code does)
    b = (uint8_t)((b & ~2) | (on ? 2 : 0));
}
// the OS's zone, once: the offsets, and the names cut to their words' initials ("Pacific Standard Time":
// "PST")
void initials(const uint16_t* w, char* out) {
    uint8_t prev = ' ';
    for (; *w; w++) {
        if (prev == ' ') *out++ = (char)(uint8_t)*w;
        prev = (uint8_t)*w;
    }
    *out = 0;
}
void get_nt_time_zone_info_() {
    uint8_t& cache = G(uint8_t, 0x45cd1a);
    if ((cache & 1) && (cache & 2)) return;
    cache |= 2;
    uint8_t tzi[0xac];
    uint32_t id = ((uint32_t(__stdcall*)(void*))game::GetTimeZoneInformation_addr)(tzi);
    if (id < 1) return;
    if (id == 2) {
        g_daylight = 1;
        g_dst_bias = -(*(int32_t*)(tzi + 0xa8) * 60);
    } else if (id == 1) g_daylight = 0;
    else return;
    g_timezone = (*(int32_t*)(tzi + 0x54) + *(int32_t*)tzi) * 60;
    initials((const uint16_t*)(tzi + 4), (char*)0x45ccd4);
    initials((const uint16_t*)(tzi + 0x58), (char*)0x45ccf3);
}
const char* tz_parse_num_(const char* p, int32_t* out) {
    int32_t v = 0;
    while ((uint8_t)*p >= '0' && (uint8_t)*p <= '9') v = v * 10 + ((uint8_t)*p++ - '0');
    *out = v;
    return p;
}
// a zone name (up to 30 characters, to `name`) and an offset [+-]hh[:mm[:ss]] (to *secs, if there is one)
const char* tz_parse_name_offset_(const char* p, char* name, int32_t* secs) {
    if (*p == ':') p++;
    const char* start = p;
    while (*p && *p != ',' && *p != '-' && *p != '+' && !((uint8_t)*p >= '0' && (uint8_t)*p <= '9')) p++;
    int32_t n = (int32_t)(p - start);
    if (n > 30) n = 30;
    memcpy(name, start, n);
    name[n] = 0;
    bool neg = false;
    if (*p == '-') { neg = true; p++; }
    else if (*p == '+') p++;
    if ((uint8_t)*p >= '0' && (uint8_t)*p <= '9') {
        int32_t h = 0, m = 0, s = 0;
        p = (const char*)watcall(game::__tz_parse_num_addr, u(p), u(&h));
        if (*p == ':') {
            p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&m));
            if (*p == ':') p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&s));
        }
        *secs = s + (m + h * 60) * 60;
        if (neg) *secs = -*secs;
    }
    return p;
}
// a rule: Jn, n or Mm.w.d, then /hh[:mm[:ss]] (2:00 if not given)
const char* tz_parse_rule_(const char* p, Tm* rule) {
    int32_t kind = -1, v;
    if (*p == 'J') { kind = 1; p++; }
    if (*p == 'M') { p++; kind = 0; }
    rule->isdst = kind;
    p = (const char*)watcall(game::__tz_parse_num_addr, u(p), u(&v));
    if (kind) rule->yday = v;
    else {
        rule->mon = v - 1;
        if (*p == '.') {
            p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&v));
            rule->mday = v;
            if (*p == '.') {
                p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&v));
                rule->wday = v;
            }
        }
        rule->yday = 0;
    }
    int32_t h = 2, m = 0, s = 0;
    if (*p == '/') {
        p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&h));
        if (*p == ':') {
            p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&m));
            if (*p == ':') p = (const char*)watcall(game::__tz_parse_num_addr, u(p + 1), u(&s));
        }
    }
    rule->sec = s;
    rule->min = m;
    rule->hour = h;
    return p;
}
// tzset: TZ ("EST5EDT,M3.2.0/2,M11.1.0"), else the OS's zone
void tzset_() {
    const char* tz = (const char*)watcall(game::getenv_addr, 0x45b5c0);
    if (!tz) { watcall(game::__GetNTTimeZoneInfo_addr); return; }
    g_daylight = 0;
    const char* p = (const char*)watcall(game::__tz_parse_name_offset_addr, u(tz), 0x45ccd4, u(&g_timezone));
    if (!*p) { G(char, 0x45ccf3) = 0; return; }
    g_daylight = 1;
    int32_t dst = g_timezone - 3600;
    p = (const char*)watcall(game::__tz_parse_name_offset_addr, u(p), 0x45ccf3, u(&dst));
    g_dst_bias = g_timezone - dst;
    if (*p == ',') p = (const char*)watcall(game::__tz_parse_rule_addr, u(p + 1), u(k_rule_start));
    if (*p == ',') {
        watcall(game::__tz_parse_rule_addr, u(p + 1), u(k_rule_end));
        // the end rule is given in daylight time: back to standard
        int32_t b = g_dst_bias;
        k_rule_end->hour -= b / 3600;
        k_rule_end->min -= b / 60 % 60;
        k_rule_end->sec -= b % 60;
    }
}

#define ADAPTER(f) uint32_t __cdecl f##_in(const WatcomArgs& a)
ADAPTER(time) { return time_((uint32_t*)a.eax); }
ADAPTER(getlocaltime) { return getlocaltime_tm_((Tm*)a.eax); }
ADAPTER(mktime) { return mktime_((Tm*)a.eax); }
ADAPTER(leapyear) { return leapyear_((int32_t)a.eax); }
ADAPTER(rule_yday) { return (uint32_t)dst_rule_yday_((const Tm*)a.eax, (int32_t)a.edx); }
ADAPTER(rules_inverted) { return dst_rules_inverted_((const Tm*)a.eax, (const Tm*)a.edx, (int32_t)a.ebx); }
ADAPTER(isindst) { return isindst_((Tm*)a.eax); }
ADAPTER(time_less) { return time_less_((const Tm*)a.eax, (const Tm*)a.edx); }
ADAPTER(brktime) { return u(brktime_(a.eax, a.edx, (int32_t)a.ebx, (Tm*)a.ecx)); }
ADAPTER(gmtime_r) { return u(gmtime_r_((const uint32_t*)a.eax, (Tm*)a.edx)); }
ADAPTER(gmtime) { return watcall(game::_gmtime_addr, a.eax, watcall(G(uint32_t, 0x45c630)) + 0x14); }
ADAPTER(set_tz_cache) { set_tz_cache_(a.eax); return 0; }
ADAPTER(nt_tz) { (void)a; get_nt_time_zone_info_(); return 0; }
ADAPTER(tzset) { (void)a; tzset_(); return 0; }
ADAPTER(parse_num) { return u(tz_parse_num_((const char*)a.eax, (int32_t*)a.edx)); }
ADAPTER(parse_name) { return u(tz_parse_name_offset_((const char*)a.eax, (char*)a.edx, (int32_t*)a.ebx)); }
ADAPTER(parse_rule) { return u(tz_parse_rule_((const char*)a.eax, (Tm*)a.edx)); }

}  // namespace

static int fp_tm_eax(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.eax, sizeof(Tm)}; return 1; }
static int fp_tm_ecx(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.ecx, sizeof(Tm)}; return 1; }
static int fp_tm_edx(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, sizeof(Tm)}; return 1; }
static int fp_time(const WatcomArgs& a, PortRegion* r, int) { if (!a.eax) return 0; r[0] = {(void*)a.eax, 4}; return 1; }
static int fp_out_edx(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 4}; return 1; }
static int fp_parse_name(const WatcomArgs& a, PortRegion* r, int) { r[0] = {(void*)a.edx, 31}; r[1] = {(void*)a.ebx, 4}; return 2; }
static int fp_gmtime(const WatcomArgs&, PortRegion* r, int) {
    r[0] = {(void*)(watcall(G(uint32_t, 0x45c630)) + 0x14), sizeof(Tm)};
    return 1;
}

PORT_FN(time, time_in, 0, fp_time, 0, 0x53, 0x52, 0x83, 0xec, 0x24)
PORT_FN(__getlocaltime_tm, getlocaltime_in, 0, fp_tm_eax, 0, 0x53, 0x51, 0x52, 0x83, 0xec)
PORT_FN(mktime, mktime_in, 0, fp_tm_eax, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__leapyear, leapyear_in, 0, 0, 0, 0x53, 0x51, 0x52, 0x89, 0xc3)
PORT_FN(__dst_rule_yday, rule_yday_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x57, 0x55)
PORT_FN(__dst_rules_inverted, rules_inverted_in, 0, 0, 0, 0x51, 0x56, 0x89, 0xd1, 0x8b)
PORT_FN(__isindst, isindst_in, 0, fp_tm_eax, 0, 0x53, 0x51, 0x52, 0x56, 0x57)
PORT_FN(__time_less, time_less_in, 0, 0, 0, 0x53, 0x51, 0x56, 0x55, 0x8b)
PORT_FN(__brktime, brktime_in, 0, fp_tm_ecx, 0, 0x56, 0x57, 0x55, 0x89, 0xc7)
PORT_FN(_gmtime, gmtime_r_in, 0, fp_tm_edx, 0, 0x53, 0x51, 0xc7, 0x42, 0x20)
PORT_FN(gmtime, gmtime_in, 0, fp_gmtime, 0, 0x53, 0x52, 0x89, 0xc3, 0xff)
PORT_FN(__set_tz_cache, set_tz_cache_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x89, 0xc2)
PORT_FN(__GetNTTimeZoneInfo, nt_tz_in, 0, 0, PORT_VOID, 0x53, 0x51, 0x52, 0x56, 0x81)
// (tzset is in two pieces with the parsers between them: a whole-function copy for a shadow check would
// miss its second half)
PORT_FN(tzset, tzset_in, 0, 0, PORT_VOID | PORT_NO_SHADOW, 0xb8, 0xc0, 0xb5, 0x45, 0x00)
PORT_FN(__tz_parse_num, parse_num_in, 0, fp_out_edx, 0, 0x53, 0x51, 0x89, 0xd1, 0x31)
PORT_FN(__tz_parse_name_offset, parse_name_in, 0, fp_parse_name, 0, 0x51, 0x56, 0x57, 0x55, 0x83)
PORT_FN(__tz_parse_rule, parse_rule_in, 0, fp_tm_edx, 0, 0x53, 0x51, 0x56, 0x83, 0xec)
