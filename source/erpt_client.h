/* SPDX-License-Identifier: GPL-2.0-only */
#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <switch.h>

#define KAICLEAR_VERSION_STR "0.1.0-beta"
#define KAICLEAR_MAX_REPORTS 50
#define KAICLEAR_MAX_ATTS    8

typedef struct {
    u8 id[20];
} ErptReportId;

typedef struct {
    ErptReportId id;
    u32  type;               /* 0 = Visible, 1 = Invisible */
    u32  flags;              /* bit 0 = Transmitted, bit 1 = HasAttachment */
    s64  timestamp_user;
    s64  timestamp_network;
    s64  report_size;

    /* Decoded from msgpack payload */
    bool parsed;
    bool is_crash;           /* CrashReportFlag or AbortFlag or 2168-* */
    bool is_abort;
    bool is_app_abort;
    char error_code[24];     /* e.g. "2168-0002" */
    char program_id[24];     /* 16-char hex Program ID */
    char app_title[64];      /* RunningApplicationTitle if present */
    char thread_name[48];    /* ThreadName if present */
    char date_str[24];       /* "YYYY-MM-DD HH:MM" */
    char uuid_short[16];     /* first 8 hex chars of id */

    /* Attachments (cmd=6, stride 0x3C on HOS 23.x) */
    u32  att_count;
    char att_names[KAICLEAR_MAX_ATTS][36];
    u32  att_sizes[KAICLEAR_MAX_ATTS];
    ErptReportId att_ids[KAICLEAR_MAX_ATTS];
} KaiErptEntry;

typedef enum {
    KAICLEAR_BATCH_ALL = 0,
    KAICLEAR_BATCH_CRASHES = 1,
    KAICLEAR_BATCH_SYSTEM = 2
} KaiBatchMode;

typedef struct {
    bool connected;
    Result last_rc;
    char error_msg[128];

    u32 count;
    u32 crash_count;
    u32 sys_count;
    u32 pending_count;
    u64 total_bytes;
    KaiErptEntry items[KAICLEAR_MAX_REPORTS];
} KaiErptState;

bool kaiclear_erpt_init(KaiErptState* st);
void kaiclear_erpt_exit(void);
bool kaiclear_erpt_refresh(KaiErptState* st);
bool kaiclear_erpt_backup(const KaiErptEntry* e, char* out_path, size_t out_cap);
bool kaiclear_erpt_delete_one(KaiErptState* st, const KaiErptEntry* e, bool do_backup,
                              char* status_msg, size_t status_cap);
int  kaiclear_erpt_delete_batch(KaiErptState* st, KaiBatchMode mode, bool do_backup,
                                int* out_failed, char* status_msg, size_t status_cap);
