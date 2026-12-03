// HTTP download (libcurl) + Ed25519 signature check. Called only from background threads.
#pragma once
#include <stdbool.h>
#include <stddef.h>

enum { NET_OK, NET_CONN_FAIL, NET_HTTP_ERR, NET_CANCEL, NET_TOO_BIG };

typedef struct { char *p; size_t n, cap, max; } Buf;
typedef struct { volatile long long done, total; } NetProg;

// set once when the app exits: every running transfer stops within ~200 ms so threads can be joined
extern volatile int net_quit;

void net_global_init(void);
void net_global_quit(void);

// GET url into b (follows redirects). b->max = size limit (0 = 64 MB). prog / cancel may be NULL.
// Returns NET_*; *http (may be NULL) = last HTTP status (0 = no response).
int net_get(const char *url, Buf *b, NetProg *prog, volatile int *cancel, long *http);
void buf_free(Buf *b);

// Ed25519 check of data against the release key (update_key.h)
bool net_sig_ok(const unsigned char sig[64], const void *data, size_t n);
