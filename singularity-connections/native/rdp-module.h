#pragma once

#include <stdint.h>

#define CONNECTIONS_RDP_ABI 1

typedef struct connections_rdp connections_rdp;

enum {
    CONNECTIONS_RDP_NOTHING = 0,
    CONNECTIONS_RDP_READY = 1,
    CONNECTIONS_RDP_FRAME = 2,
    CONNECTIONS_RDP_CLIPBOARD = 3,
    CONNECTIONS_RDP_CLOSED = 4
};

enum {
    CONNECTIONS_RDP_CLOSED_OK = 0,
    CONNECTIONS_RDP_CLOSED_ERROR = 1,
    CONNECTIONS_RDP_CLOSED_AUTH = 2,
    CONNECTIONS_RDP_CLOSED_UNTRUSTED = 3
};

struct connections_rdp_module {
    uint32_t abi;
    connections_rdp *(*open)(const char *host, int32_t port, const char *username, const char *password,
                             const char *domain, const char *trusted, int32_t width, int32_t height);
    int32_t (*start)(connections_rdp *rdp);
    void (*stop)(connections_rdp *rdp);
    void (*close)(connections_rdp *rdp);
    int32_t (*descriptor)(connections_rdp *rdp);
    int32_t (*next)(connections_rdp *rdp);
    int32_t (*reason)(connections_rdp *rdp);
    const char *(*text)(connections_rdp *rdp);
    const char *(*pending)(connections_rdp *rdp);
    int32_t (*width)(connections_rdp *rdp);
    int32_t (*height)(connections_rdp *rdp);
    int32_t (*copy)(connections_rdp *rdp, uint8_t *target, uint64_t length, int32_t width, int32_t height, int32_t *area);
    void (*mouse)(connections_rdp *rdp, uint16_t flags, int32_t x, int32_t y);
    void (*key)(connections_rdp *rdp, int32_t down, uint32_t code);
    void (*unicode)(connections_rdp *rdp, int32_t down, uint16_t code);
    void (*clipboard)(connections_rdp *rdp, const char *text);
};

typedef const struct connections_rdp_module *(*connections_rdp_entry)(void);
