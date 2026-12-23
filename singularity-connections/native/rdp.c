#define _GNU_SOURCE
#include "rdp-module.h"

#include <dlfcn.h>
#include <limits.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static const struct connections_rdp_module *module;
static int looked;

static const struct connections_rdp_module *load(void)
{
    char program[PATH_MAX];
    char path[PATH_MAX + 64];
    if (looked)
        return module;
    looked = 1;
    ssize_t length = readlink("/proc/self/exe", program, sizeof program - 1);
    if (length <= 0)
        return NULL;
    program[length] = '\0';
    for (int level = 0; level < 2; level++) {
        char *slash = strrchr(program, '/');
        if (slash == NULL)
            return NULL;
        *slash = '\0';
    }
    snprintf(path, sizeof path, "%s/lib/singularity-connections/rdp.so", program);
    void *library = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    if (library == NULL)
        return NULL;
    connections_rdp_entry entry = (connections_rdp_entry)dlsym(library, "connections_rdp_module");
    const struct connections_rdp_module *found = entry != NULL ? entry() : NULL;
    if (found == NULL || found->abi != CONNECTIONS_RDP_ABI) {
        dlclose(library);
        return NULL;
    }
    module = found;
    return module;
}

static connections_rdp *of(uint64_t handle)
{
    return (connections_rdp *)(uintptr_t)handle;
}

int32_t connections_rdp_available(void)
{
    return load() != NULL;
}

uint64_t connections_rdp_open(const char *host, int32_t port, const char *username, const char *password,
                              const char *domain, const char *trusted, int32_t width, int32_t height)
{
    if (load() == NULL)
        return 0;
    return (uint64_t)(uintptr_t)module->open(host, port, username, password, domain, trusted, width, height);
}

int32_t connections_rdp_start(uint64_t handle)
{
    return handle != 0 ? module->start(of(handle)) : 0;
}

void connections_rdp_stop(uint64_t handle)
{
    if (handle != 0)
        module->stop(of(handle));
}

void connections_rdp_close(uint64_t handle)
{
    if (handle != 0)
        module->close(of(handle));
}

int32_t connections_rdp_descriptor(uint64_t handle)
{
    return handle != 0 ? module->descriptor(of(handle)) : -1;
}

int32_t connections_rdp_next(uint64_t handle)
{
    return handle != 0 ? module->next(of(handle)) : CONNECTIONS_RDP_NOTHING;
}

int32_t connections_rdp_reason(uint64_t handle)
{
    return handle != 0 ? module->reason(of(handle)) : CONNECTIONS_RDP_CLOSED_OK;
}

const char *connections_rdp_text(uint64_t handle)
{
    return handle != 0 ? module->text(of(handle)) : "";
}

const char *connections_rdp_pending(uint64_t handle)
{
    return handle != 0 ? module->pending(of(handle)) : "";
}

int32_t connections_rdp_width(uint64_t handle)
{
    return handle != 0 ? module->width(of(handle)) : 0;
}

int32_t connections_rdp_height(uint64_t handle)
{
    return handle != 0 ? module->height(of(handle)) : 0;
}

int32_t connections_rdp_copy(uint64_t handle, uint8_t *target, uint64_t length, int32_t width, int32_t height, int32_t *area)
{
    return handle != 0 ? module->copy(of(handle), target, length, width, height, area) : 0;
}

void connections_rdp_mouse(uint64_t handle, uint16_t flags, int32_t x, int32_t y)
{
    if (handle != 0)
        module->mouse(of(handle), flags, x, y);
}

void connections_rdp_key(uint64_t handle, int32_t down, uint32_t code)
{
    if (handle != 0)
        module->key(of(handle), down, code);
}

void connections_rdp_unicode(uint64_t handle, int32_t down, uint16_t code)
{
    if (handle != 0)
        module->unicode(of(handle), down, code);
}

void connections_rdp_clipboard(uint64_t handle, const char *text)
{
    if (handle != 0)
        module->clipboard(of(handle), text);
}
