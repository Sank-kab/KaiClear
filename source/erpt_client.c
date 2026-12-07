/* SPDX-License-Identifier: GPL-2.0-only */
#include "erpt_client.h"

#include <kaihen.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>

typedef struct {
    u32 type;
    ErptReportId id;
    u8 meta_data[0x20];
    u32 flags;
    u32 pad;
    s64 timestamp_user;
    s64 timestamp_network;
    s64 report_size;
    u64 reserved[3];
} RawReportInfo;

typedef struct {
    u32 report_count;
    u32 pad;
    RawReportInfo reports[KAICLEAR_MAX_REPORTS];
} RawReportList;

_Static_assert(sizeof(RawReportInfo) == 0x70, "RawReportInfo size");
_Static_assert(sizeof(RawReportList) == 0x15E8, "RawReportList size");

static Service g_hen;
static Service g_fs_sm;
static Service g_erpt;
static Service g_mgr;
static bool    g_ready = false;

static RawReportList g_raw_list;
static u8            g_att_raw[0x1000];
static u8            g_read_buf[0x4000];
static u8            g_msg_buf[0x10000]; /* 64 KB buffer for msgpack scanning */

static void ensure_backup_dirs(void) {
    mkdir("sdmc:/kaiclear", 0777);
    mkdir("sdmc:/kaiclear/backups", 0777);
}

static void format_timestamp(s64 ts, char* out, size_t cap) {
    if (ts <= 0) {
        snprintf(out, cap, "unknown");
        return;
    }
    time_t t = (time_t)ts;
    struct tm tm_val;
    if (gmtime_r(&t, &tm_val)) {
        snprintf(out, cap, "%04d-%02d-%02d %02d:%02d",
                 tm_val.tm_year + 1900, tm_val.tm_mon + 1, tm_val.tm_mday,
                 tm_val.tm_hour, tm_val.tm_min);
    } else {
        snprintf(out, cap, "%lld", (long long)ts);
    }
}

/* --- Minimal bounds-checked MessagePack parser for Horizon OS erpt maps --- */

typedef struct {
    const u8* data;
    size_t    len;
    size_t    pos;
} MpReader;

static bool mp_read_u8(MpReader* r, u8* v) {
    if (r->pos + 1 > r->len) return false;
    *v = r->data[r->pos++];
    return true;
}
static bool mp_read_be16(MpReader* r, u16* v) {
    if (r->pos + 2 > r->len) return false;
    *v = ((u16)r->data[r->pos] << 8) | (u16)r->data[r->pos + 1];
    r->pos += 2;
    return true;
}
static bool mp_read_be32(MpReader* r, u32* v) {
    if (r->pos + 4 > r->len) return false;
    *v = ((u32)r->data[r->pos] << 24) | ((u32)r->data[r->pos + 1] << 16) |
         ((u32)r->data[r->pos + 2] << 8) | (u32)r->data[r->pos + 3];
    r->pos += 4;
    return true;
}
static bool mp_read_be64(MpReader* r, u64* v) {
    u32 hi = 0, lo = 0;
    if (!mp_read_be32(r, &hi) || !mp_read_be32(r, &lo)) return false;
    *v = ((u64)hi << 32) | (u64)lo;
    return true;
}
static bool mp_skip_bytes(MpReader* r, size_t n) {
    if (n > r->len - r->pos) return false;
    r->pos += n;
    return true;
}

static bool mp_skip_value(MpReader* r, int depth) {
    if (depth > 8) return false;
    u8 b = 0;
    if (!mp_read_u8(r, &b)) return false;
    if (b <= 0x7Fu || b >= 0xE0u) return true;
    if (b >= 0x80u && b <= 0x8Fu) {
        u32 n = b & 0xFu;
        for (u32 i = 0; i < n; i++)
            if (!mp_skip_value(r, depth + 1) || !mp_skip_value(r, depth + 1)) return false;
        return true;
    }
    if (b >= 0x90u && b <= 0x9Fu) {
        u32 n = b & 0xFu;
        for (u32 i = 0; i < n; i++)
            if (!mp_skip_value(r, depth + 1)) return false;
        return true;
    }
    if (b >= 0xA0u && b <= 0xBFu) return mp_skip_bytes(r, b & 0x1Fu);
    switch (b) {
        case 0xC0: case 0xC2: case 0xC3: return true;
        case 0xC4: case 0xD9: { u8 n = 0; return mp_read_u8(r, &n) && mp_skip_bytes(r, n); }
        case 0xC5: case 0xDA: { u16 n = 0; return mp_read_be16(r, &n) && mp_skip_bytes(r, n); }
        case 0xC6: case 0xDB: { u32 n = 0; return mp_read_be32(r, &n) && mp_skip_bytes(r, n); }
        case 0xCA: case 0xCE: case 0xD2: return mp_skip_bytes(r, 4);
        case 0xCB: case 0xCF: case 0xD3: return mp_skip_bytes(r, 8);
        case 0xCC: case 0xD0: return mp_skip_bytes(r, 1);
        case 0xCD: case 0xD1: return mp_skip_bytes(r, 2);
        case 0xD4: return mp_skip_bytes(r, 2);
        case 0xD5: return mp_skip_bytes(r, 3);
        case 0xD6: return mp_skip_bytes(r, 5);
        case 0xD7: return mp_skip_bytes(r, 9);
        case 0xD8: return mp_skip_bytes(r, 17);
        case 0xC7: { u8 n = 0; return mp_read_u8(r, &n) && mp_skip_bytes(r, (size_t)n + 1); }
        case 0xC8: { u16 n = 0; return mp_read_be16(r, &n) && mp_skip_bytes(r, (size_t)n + 1); }
        case 0xC9: { u32 n = 0; return mp_read_be32(r, &n) && mp_skip_bytes(r, (size_t)n + 1); }
        case 0xDC: {
            u16 n = 0; if (!mp_read_be16(r, &n)) return false;
            for (u32 i = 0; i < n; i++) if (!mp_skip_value(r, depth + 1)) return false;
            return true;
        }
        case 0xDD: {
            u32 n = 0; if (!mp_read_be32(r, &n) || n > 65536u) return false;
            for (u32 i = 0; i < n; i++) if (!mp_skip_value(r, depth + 1)) return false;
            return true;
        }
        case 0xDE: {
            u16 n = 0; if (!mp_read_be16(r, &n)) return false;
            for (u32 i = 0; i < n; i++)
                if (!mp_skip_value(r, depth + 1) || !mp_skip_value(r, depth + 1)) return false;
            return true;
        }
        case 0xDF: {
            u32 n = 0; if (!mp_read_be32(r, &n) || n > 65536u) return false;
            for (u32 i = 0; i < n; i++)
                if (!mp_skip_value(r, depth + 1) || !mp_skip_value(r, depth + 1)) return false;
            return true;
        }
        default: return false;
    }
}

static bool mp_read_str(MpReader* r, char* out, size_t cap) {
    u8 b = 0;
    if (!mp_read_u8(r, &b)) return false;
    u32 slen = 0;
    if (b >= 0xA0u && b <= 0xBFu) slen = b & 0x1Fu;
    else if (b == 0xD9u) { u8 n = 0; if (!mp_read_u8(r, &n)) return false; slen = n; }
    else if (b == 0xDAu) { u16 n = 0; if (!mp_read_be16(r, &n)) return false; slen = n; }
    else if (b == 0xDBu) { if (!mp_read_be32(r, &slen)) return false; }
    else { r->pos--; return false; }
    if (slen > r->len - r->pos) return false;
    size_t copy = slen < cap - 1 ? slen : cap - 1;
    for (size_t i = 0; i < copy; i++) {
        u8 ch = r->data[r->pos + i];
        out[i] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
    }
    out[copy] = '\0';
    r->pos += slen;
    return true;
}

static bool mp_read_bool(MpReader* r, bool* out) {
    u8 b = 0;
    if (!mp_read_u8(r, &b)) return false;
    if (b == 0xC2u) { *out = false; return true; }
    if (b == 0xC3u) { *out = true;  return true; }
    r->pos--;
    return false;
}

static bool mp_read_u64(MpReader* r, u64* out) {
    u8 b = 0;
    if (!mp_read_u8(r, &b)) return false;
    if (b <= 0x7Fu) { *out = b; return true; }
    if (b == 0xCCu) { u8 v = 0; if (!mp_read_u8(r, &v)) return false; *out = v; return true; }
    if (b == 0xCDu) { u16 v = 0; if (!mp_read_be16(r, &v)) return false; *out = v; return true; }
    if (b == 0xCEu) { u32 v = 0; if (!mp_read_be32(r, &v)) return false; *out = v; return true; }
    if (b == 0xCFu || b == 0xD3u) { return mp_read_be64(r, out); }
    r->pos--;
    return false;
}

static void parse_erpt_msgpack(const u8* buf, size_t len, KaiErptEntry* e) {
    MpReader r = { buf, len, 0 };
    u8 tag = 0;
    if (!mp_read_u8(&r, &tag)) return;
    u32 pairs = 0;
    if (tag >= 0x80u && tag <= 0x8Fu) pairs = tag & 0xFu;
    else if (tag == 0xDEu) { u16 n = 0; if (!mp_read_be16(&r, &n)) return; pairs = n; }
    else if (tag == 0xDFu) { if (!mp_read_be32(&r, &pairs)) return; }
    else return;
    if (pairs > 4096u) pairs = 4096u;

    for (u32 i = 0; i < pairs && r.pos < r.len; i++) {
        char key[64];
        if (!mp_read_str(&r, key, sizeof(key))) break;

        if (strcmp(key, "ErrorCode") == 0) {
            if (!mp_read_str(&r, e->error_code, sizeof(e->error_code))) {
                if (!mp_skip_value(&r, 0)) break;
            }
        } else if (strcmp(key, "ProgramId") == 0) {
            if (!mp_read_str(&r, e->program_id, sizeof(e->program_id))) {
                u64 v = 0;
                if (mp_read_u64(&r, &v)) snprintf(e->program_id, sizeof(e->program_id), "%016llx", (unsigned long long)v);
                else if (!mp_skip_value(&r, 0)) break;
            }
        } else if (strcmp(key, "RunningApplicationId") == 0 && e->program_id[0] == '\0') {
            if (!mp_read_str(&r, e->program_id, sizeof(e->program_id))) {
                u64 v = 0;
                if (mp_read_u64(&r, &v)) snprintf(e->program_id, sizeof(e->program_id), "%016llx", (unsigned long long)v);
                else if (!mp_skip_value(&r, 0)) break;
            }
        } else if (strcmp(key, "RunningApplicationTitle") == 0) {
            if (!mp_read_str(&r, e->app_title, sizeof(e->app_title))) {
                if (!mp_skip_value(&r, 0)) break;
            }
        } else if (strcmp(key, "ThreadName") == 0) {
            if (!mp_read_str(&r, e->thread_name, sizeof(e->thread_name))) {
                if (!mp_skip_value(&r, 0)) break;
            }
        } else if (strcmp(key, "CrashReportFlag") == 0) {
            bool b = false;
            if (mp_read_bool(&r, &b)) { if (b) e->is_crash = true; }
            else if (!mp_skip_value(&r, 0)) break;
        } else if (strcmp(key, "AbortFlag") == 0) {
            bool b = false;
            if (mp_read_bool(&r, &b)) e->is_abort = b;
            else if (!mp_skip_value(&r, 0)) break;
        } else if (strcmp(key, "ApplicationAbortFlag") == 0) {
            bool b = false;
            if (mp_read_bool(&r, &b)) e->is_app_abort = b;
            else if (!mp_skip_value(&r, 0)) break;
        } else {
            if (!mp_skip_value(&r, 0)) break;
        }
    }
    if (e->is_abort || e->is_app_abort || strncmp(e->error_code, "2168-", 5) == 0) {
        e->is_crash = true;
    }
    e->parsed = true;
}

static size_t read_report_payload(const ErptReportId* id, u8* dst, size_t max_len) {
    Service rpt = {0};
    if (R_FAILED(serviceDispatch(&g_erpt, 0, .out_num_objects = 1, .out_objects = &rpt))) return 0;
    size_t total = 0;
    if (R_SUCCEEDED(serviceDispatchIn(&rpt, 0, *id))) {
        while (total < max_len) {
            size_t chunk = max_len - total;
            if (chunk > sizeof(g_read_buf)) chunk = sizeof(g_read_buf);
            u32 got = 0;
            Result rc = serviceDispatchOut(&rpt, 1, got,
                .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                .buffers = {{g_read_buf, chunk}});
            if (R_FAILED(rc) || got == 0) break;
            memcpy(dst + total, g_read_buf, got);
            total += got;
        }
        serviceDispatch(&rpt, 4);
    }
    serviceClose(&rpt);
    return total;
}

static void fetch_attachments_meta(KaiErptEntry* e) {
    e->att_count = 0;
    u32 cnt = 0;
    memset(g_att_raw, 0, sizeof(g_att_raw));
    Result rc = serviceDispatchInOut(&g_mgr, 6, e->id, cnt,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
        .buffers = {{g_att_raw, sizeof(g_att_raw)}});
    if (R_FAILED(rc) || cnt == 0) return;
    if (cnt > KAICLEAR_MAX_ATTS) cnt = KAICLEAR_MAX_ATTS;
    /* Switch 2 HOS 23.x AttachmentInfo stride = 0x3C (60 bytes):
     * att_id[20] (+0x00), flags u32 (+0x14), size u32 (+0x18), name[32] (+0x1C) */
    for (u32 i = 0; i < cnt; i++) {
        const u8* p = g_att_raw + (size_t)i * 0x3C;
        memcpy(e->att_ids[i].id, p, 20);
        memcpy(&e->att_sizes[i], p + 24, 4);
        memcpy(e->att_names[i], p + 28, 32);
        e->att_names[i][32] = '\0';
        for (int k = 0; e->att_names[i][k]; k++) {
            u8 ch = (u8)e->att_names[i][k];
            if (ch < 0x20 || ch >= 0x7F || ch == '/' || ch == '\\' || ch == ':' ||
                ch == '*' || ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') {
                e->att_names[i][k] = '_';
            }
        }
    }
    e->att_count = cnt;
}

bool kaiclear_erpt_init(KaiErptState* st) {
    if (g_ready) kaiclear_erpt_exit();
    memset(st, 0, sizeof(*st));
    Service ro = {0};
    Result rc = kaihenGetRoSession(&ro);
    if (R_FAILED(rc)) {
        st->last_rc = rc;
        snprintf(st->error_msg, sizeof(st->error_msg), "kaiHEN RO session unavailable (0x%08X)", rc);
        return false;
    }
    rc = kaihenOpenHomebrewSession(&ro, &g_hen);
    if (R_FAILED(rc)) {
        st->last_rc = rc;
        snprintf(st->error_msg, sizeof(st->error_msg), "kaiHEN homebrew session failed (0x%08X)", rc);
        return false;
    }
    Handle sm_h = INVALID_HANDLE;
    rc = henGetServiceManager(&g_hen, &sm_h);
    if (R_FAILED(rc)) {
        serviceClose(&g_hen);
        st->last_rc = rc;
        snprintf(st->error_msg, sizeof(st->error_msg), "henGetServiceManager failed (0x%08X)", rc);
        return false;
    }
    serviceCreate(&g_fs_sm, sm_h);

    u64 name64 = 0;
    const char* ename = "erpt:r";
    for (size_t i = 0; ename[i]; i++) name64 |= ((u64)(u8)ename[i]) << (8 * i);
    Handle erpt_h = INVALID_HANDLE;
    rc = serviceDispatchIn(&g_fs_sm, 1, name64,
        .out_handle_attrs = {SfOutHandleAttr_HipcMove},
        .out_handles = &erpt_h);
    if (R_FAILED(rc)) {
        serviceClose(&g_fs_sm);
        serviceClose(&g_hen);
        st->last_rc = rc;
        snprintf(st->error_msg, sizeof(st->error_msg), "smGetService(erpt:r) failed (0x%08X)", rc);
        return false;
    }
    serviceCreate(&g_erpt, erpt_h);

    rc = serviceDispatch(&g_erpt, 1, .out_num_objects = 1, .out_objects = &g_mgr);
    if (R_FAILED(rc)) {
        serviceClose(&g_erpt);
        serviceClose(&g_fs_sm);
        serviceClose(&g_hen);
        st->last_rc = rc;
        snprintf(st->error_msg, sizeof(st->error_msg), "erpt OpenManager failed (0x%08X)", rc);
        return false;
    }

    g_ready = true;
    st->connected = true;
    return kaiclear_erpt_refresh(st);
}

void kaiclear_erpt_exit(void) {
    if (!g_ready) return;
    serviceClose(&g_mgr);
    serviceClose(&g_erpt);
    serviceClose(&g_fs_sm);
    serviceClose(&g_hen);
    g_ready = false;
}

static int cmp_entry_newest_first(const void* a, const void* b) {
    const KaiErptEntry* ea = (const KaiErptEntry*)a;
    const KaiErptEntry* eb = (const KaiErptEntry*)b;
    if (eb->timestamp_user > ea->timestamp_user) return 1;
    if (eb->timestamp_user < ea->timestamp_user) return -1;
    return 0;
}

bool kaiclear_erpt_refresh(KaiErptState* st) {
    if (!g_ready) return false;
    st->count = 0;
    st->crash_count = 0;
    st->sys_count = 0;
    st->pending_count = 0;
    st->total_bytes = 0;
    st->error_msg[0] = '\0';

    memset(&g_raw_list, 0, sizeof(g_raw_list));
    u32 filter = 2; /* ReportType_Any */
    Result rc = serviceDispatchIn(&g_mgr, 0, filter,
        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
        .buffers = {{&g_raw_list, sizeof(g_raw_list)}});
    st->last_rc = rc;
    if (R_FAILED(rc)) {
        snprintf(st->error_msg, sizeof(st->error_msg), "GetReportList failed (0x%08X)", rc);
        return false;
    }

    u32 n = g_raw_list.report_count;
    if (n > KAICLEAR_MAX_REPORTS) n = KAICLEAR_MAX_REPORTS;

    for (u32 i = 0; i < n; i++) {
        const RawReportInfo* raw = &g_raw_list.reports[i];
        KaiErptEntry* e = &st->items[i];
        memset(e, 0, sizeof(*e));
        e->id = raw->id;
        e->type = raw->type;
        e->flags = raw->flags;
        e->timestamp_user = raw->timestamp_user;
        e->timestamp_network = raw->timestamp_network;
        e->report_size = raw->report_size;
        format_timestamp(raw->timestamp_user, e->date_str, sizeof(e->date_str));
        snprintf(e->uuid_short, sizeof(e->uuid_short), "%02x%02x%02x%02x",
                 raw->id.id[0], raw->id.id[1], raw->id.id[2], raw->id.id[3]);

        size_t got = read_report_payload(&e->id, g_msg_buf, sizeof(g_msg_buf));
        if (got > 0) parse_erpt_msgpack(g_msg_buf, got, e);
        if (e->error_code[0] == '\0') snprintf(e->error_code, sizeof(e->error_code), "unknown");

        fetch_attachments_meta(e);

        if (e->is_crash) st->crash_count++;
        else st->sys_count++;
        if ((e->flags & 1u) == 0) st->pending_count++;
        if (e->report_size > 0) st->total_bytes += (u64)e->report_size;
        for (u32 a = 0; a < e->att_count; a++) st->total_bytes += e->att_sizes[a];
    }

    st->count = n;
    if (n > 1) qsort(st->items, n, sizeof(KaiErptEntry), cmp_entry_newest_first);
    return true;
}

bool kaiclear_erpt_backup(const KaiErptEntry* e, char* out_path, size_t out_cap) {
    if (!g_ready || !e) return false;
    ensure_backup_dirs();

    char safe_code[24];
    size_t k = 0;
    for (; e->error_code[k] && k < sizeof(safe_code) - 1; k++) {
        char c = e->error_code[k];
        safe_code[k] = ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') ||
                        (c >= 'a' && c <= 'z') || c == '-') ? c : '_';
    }
    safe_code[k] = '\0';

    char base[192];
    snprintf(base, sizeof(base), "sdmc:/kaiclear/backups/%lld_%s_%s",
             (long long)e->timestamp_user, safe_code[0] ? safe_code : "report", e->uuid_short);

    char mpath[256];
    snprintf(mpath, sizeof(mpath), "%s.msgpack", base);
    if (out_path && out_cap > 0) snprintf(out_path, out_cap, "%s", mpath);

    /* Write full report payload via streaming IReport::Read */
    Service rpt = {0};
    if (R_FAILED(serviceDispatch(&g_erpt, 0, .out_num_objects = 1, .out_objects = &rpt))) return false;
    bool ok = false;
    if (R_SUCCEEDED(serviceDispatchIn(&rpt, 0, e->id))) {
        FILE* f = fopen(mpath, "wb");
        if (f) {
            bool write_ok = true;
            for (int c = 0; c < 256; c++) {
                u32 got = 0;
                Result rc = serviceDispatchOut(&rpt, 1, got,
                    .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                    .buffers = {{g_read_buf, sizeof(g_read_buf)}});
                if (R_FAILED(rc) || got == 0) break;
                if (fwrite(g_read_buf, 1, got, f) != got) {
                    write_ok = false;
                    break;
                }
            }
            if (fclose(f) != 0) write_ok = false;
            ok = write_ok;
        }
        serviceDispatch(&rpt, 4);
    }
    serviceClose(&rpt);

    /* Also back up all attachments if present */
    for (u32 i = 0; i < e->att_count; i++) {
        Service att = {0};
        if (R_FAILED(serviceDispatch(&g_erpt, 2, .out_num_objects = 1, .out_objects = &att))) continue;
        if (R_SUCCEEDED(serviceDispatchIn(&att, 0, e->att_ids[i]))) {
            char apath[256];
            snprintf(apath, sizeof(apath), "%s_%s", base, e->att_names[i][0] ? e->att_names[i] : "att.bin");
            FILE* af = fopen(apath, "wb");
            if (af) {
                for (int c = 0; c < 256; c++) {
                    u32 got = 0;
                    Result rc = serviceDispatchOut(&att, 1, got,
                        .buffer_attrs = {SfBufferAttr_HipcMapAlias | SfBufferAttr_Out},
                        .buffers = {{g_read_buf, sizeof(g_read_buf)}});
                    if (R_FAILED(rc) || got == 0) break;
                    fwrite(g_read_buf, 1, got, af);
                }
                fclose(af);
            }
            serviceDispatch(&att, 4);
        }
        serviceClose(&att);
    }
    return ok;
}

bool kaiclear_erpt_delete_one(KaiErptState* st, const KaiErptEntry* e, bool do_backup,
                              char* status_msg, size_t status_cap) {
    if (!g_ready || !st || !e) return false;
    if (do_backup) {
        if (!kaiclear_erpt_backup(e, NULL, 0)) {
            snprintf(status_msg, status_cap, "Backup to SD failed - deletion aborted for safety.");
            return false;
        }
    }
    ErptReportId id_copy = e->id;
    char code_copy[24];
    snprintf(code_copy, sizeof(code_copy), "%s", e->error_code);

    Result rc = serviceDispatchIn(&g_mgr, 3, id_copy); /* Official IManager::DeleteReport */
    st->last_rc = rc;
    if (R_FAILED(rc)) {
        snprintf(status_msg, status_cap, "DeleteReport(%s) failed: 0x%08X", code_copy, rc);
        return false;
    }
    kaiclear_erpt_refresh(st);
    snprintf(status_msg, status_cap, "Removed %s%s (%u left in NAND).",
             code_copy, do_backup ? " (backed up to SD)" : "", st->count);
    return true;
}

int kaiclear_erpt_delete_batch(KaiErptState* st, KaiBatchMode mode, bool do_backup,
                               int* out_failed, char* status_msg, size_t status_cap) {
    if (out_failed) *out_failed = 0;
    if (!g_ready || !st) return 0;

    /* Snapshot target list first because deletion mutates the journal */
    static KaiErptEntry targets[KAICLEAR_MAX_REPORTS];
    u32 tcount = 0;
    for (u32 i = 0; i < st->count && tcount < KAICLEAR_MAX_REPORTS; i++) {
        if (mode == KAICLEAR_BATCH_CRASHES && !st->items[i].is_crash) continue;
        if (mode == KAICLEAR_BATCH_SYSTEM  &&  st->items[i].is_crash) continue;
        targets[tcount++] = st->items[i];
    }
    if (tcount == 0) {
        snprintf(status_msg, status_cap,
                 mode == KAICLEAR_BATCH_CRASHES ? "No crash reports to clean." :
                 (mode == KAICLEAR_BATCH_SYSTEM ? "No system reports to clean." : "No reports in NAND."));
        return 0;
    }

    int deleted = 0, failed = 0;
    for (u32 i = 0; i < tcount; i++) {
        if (do_backup && !kaiclear_erpt_backup(&targets[i], NULL, 0)) {
            failed++;
            continue;
        }
        Result rc = serviceDispatchIn(&g_mgr, 3, targets[i].id);
        if (R_SUCCEEDED(rc)) deleted++;
        else failed++;
    }
    if (out_failed) *out_failed = failed;
    kaiclear_erpt_refresh(st);
    snprintf(status_msg, status_cap, "Cleaned %d report(s)%s%s (%u left in NAND).",
             deleted, do_backup ? " (backed up)" : "",
             failed ? " - some failed" : "", st->count);
    return deleted;
}
