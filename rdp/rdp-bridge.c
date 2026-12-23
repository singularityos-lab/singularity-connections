#define _GNU_SOURCE
#include "rdp-module.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <freerdp/channels/channels.h>
#include <freerdp/channels/cliprdr.h>
#include <freerdp/client.h>
#include <freerdp/client/channels.h>
#include <freerdp/client/cliprdr.h>
#include <freerdp/event.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/input.h>
#include <freerdp/settings.h>
#include <winpr/string.h>
#include <winpr/synch.h>
#include <winpr/user.h>

#define LEAST(a, b) ((a) < (b) ? (a) : (b))
#define MOST(a, b) ((a) > (b) ? (a) : (b))

typedef struct {
    rdpClientContext common;
    connections_rdp *owner;
} client_context;

enum { INPUT_MOUSE, INPUT_KEY, INPUT_UNICODE, INPUT_CLIPBOARD };

struct input {
    struct input *next;
    int kind;
    uint16_t flags;
    int32_t x;
    int32_t y;
    uint32_t code;
    int down;
};

struct event {
    struct event *next;
    int kind;
    int reason;
    char *text;
};

struct connections_rdp {
    rdpContext *context;
    pthread_mutex_t lock;
    struct input *inputs;
    struct input *last_input;
    struct event *events;
    struct event *last_event;
    struct event *current;
    HANDLE wake;
    int notice;
    atomic_int stop;
    atomic_int owners;
    int32_t width;
    int32_t height;
    int32_t left, top, right, bottom;
    int dirty;
    int frame_waiting;
    char *trusted;
    char *pending;
    char *shown_pending;
    char *username;
    char *password;
    char *domain;
    CliprdrClientContext *clip;
    int clip_ready;
    char *local_text;
};

static int32_t between(int32_t value, int32_t least, int32_t most)
{
    return value < least ? least : value > most ? most : value;
}

static char *copy_of(const char *text)
{
    return strdup(text != NULL ? text : "");
}

static connections_rdp *owner_of(rdpContext *context)
{
    return ((client_context *)context)->owner;
}

static void retain(connections_rdp *rdp)
{
    atomic_fetch_add(&rdp->owners, 1);
}

static void free_event(struct event *event)
{
    if (event == NULL)
        return;
    free(event->text);
    free(event);
}

static void release(connections_rdp *rdp)
{
    if (atomic_fetch_sub(&rdp->owners, 1) != 1)
        return;
    if (rdp->context != NULL)
        freerdp_client_context_free(rdp->context);
    while (rdp->inputs != NULL) {
        struct input *next = rdp->inputs->next;
        free(rdp->inputs);
        rdp->inputs = next;
    }
    while (rdp->events != NULL) {
        struct event *next = rdp->events->next;
        free_event(rdp->events);
        rdp->events = next;
    }
    free_event(rdp->current);
    if (rdp->wake != NULL)
        CloseHandle(rdp->wake);
    if (rdp->notice >= 0)
        close(rdp->notice);
    pthread_mutex_destroy(&rdp->lock);
    free(rdp->trusted);
    free(rdp->pending);
    free(rdp->shown_pending);
    free(rdp->username);
    free(rdp->password);
    free(rdp->domain);
    free(rdp->local_text);
    free(rdp);
}

static void post(connections_rdp *rdp, int kind, int reason, const char *text)
{
    struct event *event = calloc(1, sizeof *event);
    uint64_t one = 1;
    if (event == NULL)
        return;
    event->kind = kind;
    event->reason = reason;
    event->text = copy_of(text);
    pthread_mutex_lock(&rdp->lock);
    if (rdp->last_event != NULL)
        rdp->last_event->next = event;
    else
        rdp->events = event;
    rdp->last_event = event;
    pthread_mutex_unlock(&rdp->lock);
    ssize_t written = write(rdp->notice, &one, sizeof one);
    (void)written;
}

static void schedule_frame(connections_rdp *rdp)
{
    if (rdp->frame_waiting)
        return;
    rdp->frame_waiting = 1;
    post(rdp, CONNECTIONS_RDP_FRAME, 0, NULL);
}

static BOOL on_begin_paint(rdpContext *context)
{
    rdpGdi *gdi = context->gdi;
    pthread_mutex_lock(&owner_of(context)->lock);
    gdi->primary->hdc->hwnd->invalid->null = TRUE;
    gdi->primary->hdc->hwnd->ninvalid = 0;
    return TRUE;
}

static BOOL on_end_paint(rdpContext *context)
{
    connections_rdp *rdp = owner_of(context);
    HGDI_RGN invalid = context->gdi->primary->hdc->hwnd->invalid;
    if (!invalid->null) {
        int32_t left = invalid->x, top = invalid->y;
        int32_t right = invalid->x + invalid->w, bottom = invalid->y + invalid->h;
        if (!rdp->dirty) {
            rdp->left = left;
            rdp->top = top;
            rdp->right = right;
            rdp->bottom = bottom;
        } else {
            rdp->left = LEAST(rdp->left, left);
            rdp->top = LEAST(rdp->top, top);
            rdp->right = MOST(rdp->right, right);
            rdp->bottom = MOST(rdp->bottom, bottom);
        }
        rdp->dirty = 1;
        schedule_frame(rdp);
    }
    pthread_mutex_unlock(&rdp->lock);
    return TRUE;
}

static BOOL on_desktop_resize(rdpContext *context)
{
    connections_rdp *rdp = owner_of(context);
    int32_t width = freerdp_settings_get_uint32(context->settings, FreeRDP_DesktopWidth);
    int32_t height = freerdp_settings_get_uint32(context->settings, FreeRDP_DesktopHeight);
    pthread_mutex_lock(&rdp->lock);
    BOOL done = gdi_resize(context->gdi, width, height);
    rdp->width = width;
    rdp->height = height;
    rdp->left = 0;
    rdp->top = 0;
    rdp->right = width;
    rdp->bottom = height;
    rdp->dirty = 1;
    schedule_frame(rdp);
    pthread_mutex_unlock(&rdp->lock);
    return done;
}

static UINT announce_clipboard(connections_rdp *rdp)
{
    CliprdrClientContext *clip = rdp->clip;
    if (clip == NULL || !rdp->clip_ready)
        return CHANNEL_RC_OK;
    pthread_mutex_lock(&rdp->lock);
    int has_text = rdp->local_text != NULL;
    pthread_mutex_unlock(&rdp->lock);
    CLIPRDR_FORMAT format = {.formatId = CF_UNICODETEXT, .formatName = NULL};
    CLIPRDR_FORMAT_LIST list = {0};
    list.common.msgType = CB_FORMAT_LIST;
    list.numFormats = has_text ? 1 : 0;
    list.formats = has_text ? &format : NULL;
    return clip->ClientFormatList(clip, &list);
}

static UINT on_clip_ready(CliprdrClientContext *clip, const CLIPRDR_MONITOR_READY *ready)
{
    connections_rdp *rdp = clip->custom;
    CLIPRDR_GENERAL_CAPABILITY_SET general = {0};
    CLIPRDR_CAPABILITIES capabilities = {0};
    (void)ready;
    general.capabilitySetType = CB_CAPSTYPE_GENERAL;
    general.capabilitySetLength = CB_CAPSTYPE_GENERAL_LEN;
    general.version = CB_CAPS_VERSION_2;
    general.generalFlags = CB_USE_LONG_FORMAT_NAMES;
    capabilities.cCapabilitiesSets = 1;
    capabilities.capabilitySets = (CLIPRDR_CAPABILITY_SET *)&general;
    UINT code = clip->ClientCapabilities(clip, &capabilities);
    if (code != CHANNEL_RC_OK)
        return code;
    rdp->clip_ready = 1;
    return announce_clipboard(rdp);
}

static UINT on_clip_capabilities(CliprdrClientContext *clip, const CLIPRDR_CAPABILITIES *capabilities)
{
    (void)clip;
    (void)capabilities;
    return CHANNEL_RC_OK;
}

static UINT on_clip_formats(CliprdrClientContext *clip, const CLIPRDR_FORMAT_LIST *list)
{
    CLIPRDR_FORMAT_LIST_RESPONSE response = {0};
    response.common.msgType = CB_FORMAT_LIST_RESPONSE;
    response.common.msgFlags = CB_RESPONSE_OK;
    UINT code = clip->ClientFormatListResponse(clip, &response);
    if (code != CHANNEL_RC_OK)
        return code;
    for (UINT32 i = 0; i < list->numFormats; i++) {
        if (list->formats[i].formatId == CF_UNICODETEXT) {
            CLIPRDR_FORMAT_DATA_REQUEST request = {0};
            request.common.msgType = CB_FORMAT_DATA_REQUEST;
            request.requestedFormatId = CF_UNICODETEXT;
            return clip->ClientFormatDataRequest(clip, &request);
        }
    }
    return CHANNEL_RC_OK;
}

static UINT on_clip_formats_answer(CliprdrClientContext *clip, const CLIPRDR_FORMAT_LIST_RESPONSE *response)
{
    (void)clip;
    (void)response;
    return CHANNEL_RC_OK;
}

static UINT on_clip_data(CliprdrClientContext *clip, const CLIPRDR_FORMAT_DATA_RESPONSE *response)
{
    connections_rdp *rdp = clip->custom;
    if (!(response->common.msgFlags & CB_RESPONSE_OK) || response->requestedFormatData == NULL ||
        response->common.dataLen < 2)
        return CHANNEL_RC_OK;
    const WCHAR *wide = (const WCHAR *)response->requestedFormatData;
    size_t units = response->common.dataLen / 2;
    while (units > 0 && wide[units - 1] == 0)
        units--;
    char *text = units > 0 ? ConvertWCharNToUtf8Alloc(wide, units, NULL) : strdup("");
    if (text == NULL)
        return CHANNEL_RC_OK;
    pthread_mutex_lock(&rdp->lock);
    free(rdp->local_text);
    rdp->local_text = strdup(text);
    pthread_mutex_unlock(&rdp->lock);
    post(rdp, CONNECTIONS_RDP_CLIPBOARD, 0, text);
    free(text);
    return CHANNEL_RC_OK;
}

static char *with_carriage_returns(const char *text)
{
    size_t length = strlen(text), lines = 0;
    for (const char *at = text; *at != '\0'; at++)
        lines += *at == '\n';
    char *made = malloc(length + lines + 1);
    char *to = made;
    if (made == NULL)
        return NULL;
    for (const char *at = text; *at != '\0'; at++) {
        if (*at == '\n')
            *to++ = '\r';
        *to++ = *at;
    }
    *to = '\0';
    return made;
}

static UINT on_clip_wanted(CliprdrClientContext *clip, const CLIPRDR_FORMAT_DATA_REQUEST *request)
{
    connections_rdp *rdp = clip->custom;
    CLIPRDR_FORMAT_DATA_RESPONSE response = {0};
    WCHAR *wide = NULL;
    size_t units = 0;
    response.common.msgType = CB_FORMAT_DATA_RESPONSE;
    pthread_mutex_lock(&rdp->lock);
    if (request->requestedFormatId == CF_UNICODETEXT && rdp->local_text != NULL) {
        char *text = with_carriage_returns(rdp->local_text);
        if (text != NULL)
            wide = ConvertUtf8ToWCharAlloc(text, &units);
        free(text);
    }
    pthread_mutex_unlock(&rdp->lock);
    if (wide != NULL) {
        response.common.msgFlags = CB_RESPONSE_OK;
        response.common.dataLen = (UINT32)((units + 1) * 2);
        response.requestedFormatData = (const BYTE *)wide;
    } else {
        response.common.msgFlags = CB_RESPONSE_FAIL;
    }
    UINT code = clip->ClientFormatDataResponse(clip, &response);
    free(wide);
    return code;
}

static void on_channel_connected(void *context, const ChannelConnectedEventArgs *event)
{
    connections_rdp *rdp = owner_of(context);
    if (strcmp(event->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        CliprdrClientContext *clip = event->pInterface;
        clip->custom = rdp;
        clip->MonitorReady = on_clip_ready;
        clip->ServerCapabilities = on_clip_capabilities;
        clip->ServerFormatList = on_clip_formats;
        clip->ServerFormatListResponse = on_clip_formats_answer;
        clip->ServerFormatDataResponse = on_clip_data;
        clip->ServerFormatDataRequest = on_clip_wanted;
        rdp->clip = clip;
        return;
    }
    freerdp_client_OnChannelConnectedEventHandler(context, event);
}

static void on_channel_disconnected(void *context, const ChannelDisconnectedEventArgs *event)
{
    connections_rdp *rdp = owner_of(context);
    if (strcmp(event->name, CLIPRDR_SVC_CHANNEL_NAME) == 0) {
        CliprdrClientContext *clip = event->pInterface;
        clip->custom = NULL;
        rdp->clip = NULL;
        rdp->clip_ready = 0;
        return;
    }
    freerdp_client_OnChannelDisconnectedEventHandler(context, event);
}

static BOOL on_pre_connect(freerdp *instance)
{
    rdpSettings *settings = instance->context->settings;
    freerdp_settings_set_uint32(settings, FreeRDP_OsMajorType, OSMAJORTYPE_UNIX);
    freerdp_settings_set_uint32(settings, FreeRDP_OsMinorType, OSMINORTYPE_NATIVE_WAYLAND);
    PubSub_SubscribeChannelConnected(instance->context->pubSub, on_channel_connected);
    PubSub_SubscribeChannelDisconnected(instance->context->pubSub, on_channel_disconnected);
    return TRUE;
}

static BOOL on_post_connect(freerdp *instance)
{
    connections_rdp *rdp = owner_of(instance->context);
    if (!gdi_init(instance, PIXEL_FORMAT_BGRX32))
        return FALSE;
    instance->context->update->BeginPaint = on_begin_paint;
    instance->context->update->EndPaint = on_end_paint;
    instance->context->update->DesktopResize = on_desktop_resize;
    pthread_mutex_lock(&rdp->lock);
    rdp->width = instance->context->gdi->width;
    rdp->height = instance->context->gdi->height;
    pthread_mutex_unlock(&rdp->lock);
    return TRUE;
}

static void on_post_disconnect(freerdp *instance)
{
    if (instance == NULL || instance->context == NULL)
        return;
    PubSub_UnsubscribeChannelConnected(instance->context->pubSub, on_channel_connected);
    PubSub_UnsubscribeChannelDisconnected(instance->context->pubSub, on_channel_disconnected);
    gdi_free(instance);
}

static BOOL on_authenticate(freerdp *instance, char **username, char **password, char **domain, rdp_auth_reason reason)
{
    connections_rdp *rdp = owner_of(instance->context);
    (void)reason;
    if (*rdp->password == '\0')
        return FALSE;
    if (*username == NULL)
        *username = strdup(rdp->username);
    if (*password == NULL || **password == '\0') {
        free(*password);
        *password = strdup(rdp->password);
    }
    if ((*domain == NULL || **domain == '\0') && *rdp->domain != '\0') {
        free(*domain);
        *domain = strdup(rdp->domain);
    }
    return TRUE;
}

static DWORD check_fingerprint(connections_rdp *rdp, const char *fingerprint)
{
    if (fingerprint != NULL && strcasecmp(fingerprint, rdp->trusted) == 0)
        return 2;
    pthread_mutex_lock(&rdp->lock);
    free(rdp->pending);
    rdp->pending = copy_of(fingerprint);
    pthread_mutex_unlock(&rdp->lock);
    return 0;
}

static DWORD on_verify_certificate(freerdp *instance, const char *host, UINT16 port, const char *common_name,
                                   const char *subject, const char *issuer, const char *fingerprint, DWORD flags)
{
    (void)host;
    (void)port;
    (void)common_name;
    (void)subject;
    (void)issuer;
    (void)flags;
    return check_fingerprint(owner_of(instance->context), fingerprint);
}

static DWORD on_verify_changed(freerdp *instance, const char *host, UINT16 port, const char *common_name,
                               const char *subject, const char *issuer, const char *fingerprint,
                               const char *old_subject, const char *old_issuer, const char *old_fingerprint,
                               DWORD flags)
{
    (void)host;
    (void)port;
    (void)common_name;
    (void)subject;
    (void)issuer;
    (void)old_subject;
    (void)old_issuer;
    (void)old_fingerprint;
    (void)flags;
    return check_fingerprint(owner_of(instance->context), fingerprint);
}

static BOOL on_client_new(freerdp *instance, rdpContext *context)
{
    (void)context;
    instance->PreConnect = on_pre_connect;
    instance->PostConnect = on_post_connect;
    instance->PostDisconnect = on_post_disconnect;
    instance->AuthenticateEx = on_authenticate;
    instance->VerifyCertificateEx = on_verify_certificate;
    instance->VerifyChangedCertificateEx = on_verify_changed;
    return TRUE;
}

static void describe(rdpSettings *settings, connections_rdp *rdp, const char *host, int32_t port, int32_t width, int32_t height)
{
    freerdp_settings_set_string(settings, FreeRDP_ServerHostname, host);
    freerdp_settings_set_uint32(settings, FreeRDP_ServerPort, port > 0 ? port : 3389);
    if (*rdp->username != '\0')
        freerdp_settings_set_string(settings, FreeRDP_Username, rdp->username);
    if (*rdp->password != '\0') {
        freerdp_settings_set_string(settings, FreeRDP_Password, rdp->password);
        freerdp_settings_set_bool(settings, FreeRDP_AutoLogonEnabled, TRUE);
    }
    if (*rdp->domain != '\0')
        freerdp_settings_set_string(settings, FreeRDP_Domain, rdp->domain);
    freerdp_settings_set_uint32(settings, FreeRDP_DesktopWidth, between(width, 640, 8192) & ~1);
    freerdp_settings_set_uint32(settings, FreeRDP_DesktopHeight, between(height, 480, 8192));
    freerdp_settings_set_uint32(settings, FreeRDP_ColorDepth, 32);
    freerdp_settings_set_bool(settings, FreeRDP_SoftwareGdi, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_SupportGraphicsPipeline, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_GfxH264, FALSE);
    freerdp_settings_set_bool(settings, FreeRDP_GfxAVC444, FALSE);
    freerdp_settings_set_bool(settings, FreeRDP_RemoteFxCodec, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_SupportDisplayControl, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_DynamicResolutionUpdate, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_NetworkAutoDetect, TRUE);
    freerdp_settings_set_uint32(settings, FreeRDP_ConnectionType, CONNECTION_TYPE_AUTODETECT);
    freerdp_settings_set_bool(settings, FreeRDP_AllowFontSmoothing, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_AllowDesktopComposition, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_AutoReconnectionEnabled, TRUE);
    freerdp_settings_set_bool(settings, FreeRDP_RedirectClipboard, TRUE);
    freerdp_settings_set_uint32(settings, FreeRDP_KeyboardLayout, 0);
}

static connections_rdp *open_client(const char *host, int32_t port, const char *username, const char *password,
                                    const char *domain, const char *trusted, int32_t width, int32_t height)
{
    RDP_CLIENT_ENTRY_POINTS points;
    memset(&points, 0, sizeof points);
    points.Version = RDP_CLIENT_INTERFACE_VERSION;
    points.Size = sizeof(RDP_CLIENT_ENTRY_POINTS_V1);
    points.ContextSize = sizeof(client_context);
    points.ClientNew = on_client_new;
    rdpContext *context = freerdp_client_context_new(&points);
    if (context == NULL)
        return NULL;
    connections_rdp *rdp = calloc(1, sizeof *rdp);
    if (rdp == NULL) {
        freerdp_client_context_free(context);
        return NULL;
    }
    pthread_mutexattr_t kind;
    pthread_mutexattr_init(&kind);
    pthread_mutexattr_settype(&kind, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&rdp->lock, &kind);
    pthread_mutexattr_destroy(&kind);
    atomic_init(&rdp->owners, 1);
    atomic_init(&rdp->stop, 0);
    rdp->context = context;
    ((client_context *)context)->owner = rdp;
    rdp->wake = CreateEventA(NULL, TRUE, FALSE, NULL);
    rdp->notice = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    rdp->trusted = copy_of(trusted);
    rdp->pending = copy_of(NULL);
    rdp->shown_pending = copy_of(NULL);
    rdp->username = copy_of(username);
    rdp->password = copy_of(password);
    rdp->domain = copy_of(domain);
    if (rdp->wake == NULL || rdp->notice < 0) {
        release(rdp);
        return NULL;
    }
    describe(context->settings, rdp, host, port, width, height);
    return rdp;
}

static struct input *take_input(connections_rdp *rdp)
{
    pthread_mutex_lock(&rdp->lock);
    struct input *input = rdp->inputs;
    if (input != NULL) {
        rdp->inputs = input->next;
        if (rdp->inputs == NULL)
            rdp->last_input = NULL;
    }
    pthread_mutex_unlock(&rdp->lock);
    return input;
}

static void send_inputs(connections_rdp *rdp)
{
    rdpInput *target = rdp->context->input;
    struct input *input;
    while ((input = take_input(rdp)) != NULL) {
        if (input->kind == INPUT_MOUSE)
            freerdp_input_send_mouse_event(target, input->flags, input->x, input->y);
        else if (input->kind == INPUT_KEY)
            freerdp_input_send_keyboard_event_ex(target, input->down, FALSE, input->code);
        else if (input->kind == INPUT_UNICODE)
            freerdp_input_send_unicode_keyboard_event(target, input->down ? 0 : KBD_FLAGS_RELEASE, (UINT16)input->code);
        else
            announce_clipboard(rdp);
        free(input);
    }
}

static int refused(UINT32 code)
{
    return code == FREERDP_ERROR_AUTHENTICATION_FAILED || code == FREERDP_ERROR_CONNECT_LOGON_FAILURE ||
           code == FREERDP_ERROR_CONNECT_WRONG_PASSWORD || code == FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS ||
           code == FREERDP_ERROR_CONNECT_CANCELLED;
}

static void *run(void *data)
{
    connections_rdp *rdp = data;
    freerdp *instance = rdp->context->instance;
    if (!freerdp_connect(instance)) {
        UINT32 code = freerdp_get_last_error(rdp->context);
        int reason = CONNECTIONS_RDP_CLOSED_ERROR;
        pthread_mutex_lock(&rdp->lock);
        int untrusted = *rdp->pending != '\0';
        pthread_mutex_unlock(&rdp->lock);
        if (untrusted)
            reason = CONNECTIONS_RDP_CLOSED_UNTRUSTED;
        else if (refused(code))
            reason = CONNECTIONS_RDP_CLOSED_AUTH;
        if (atomic_load(&rdp->stop))
            reason = CONNECTIONS_RDP_CLOSED_OK;
        post(rdp, CONNECTIONS_RDP_CLOSED, reason, freerdp_get_last_error_string(code));
        release(rdp);
        return NULL;
    }
    post(rdp, CONNECTIONS_RDP_READY, 0, NULL);
    HANDLE handles[MAXIMUM_WAIT_OBJECTS];
    const char *failure = NULL;
    while (!atomic_load(&rdp->stop) && !freerdp_shall_disconnect_context(rdp->context)) {
        DWORD count = freerdp_get_event_handles(rdp->context, handles, ARRAYSIZE(handles) - 1);
        if (count == 0) {
            failure = "event handles";
            break;
        }
        handles[count++] = rdp->wake;
        if (WaitForMultipleObjects(count, handles, FALSE, 100) == WAIT_FAILED) {
            failure = "wait";
            break;
        }
        ResetEvent(rdp->wake);
        send_inputs(rdp);
        if (!freerdp_check_event_handles(rdp->context)) {
            UINT32 code = freerdp_get_last_error(rdp->context);
            if (code != FREERDP_ERROR_SUCCESS)
                failure = freerdp_get_last_error_string(code);
            break;
        }
    }
    int stopped = atomic_load(&rdp->stop);
    freerdp_disconnect(instance);
    post(rdp, CONNECTIONS_RDP_CLOSED, stopped || failure == NULL ? CONNECTIONS_RDP_CLOSED_OK : CONNECTIONS_RDP_CLOSED_ERROR,
         failure);
    release(rdp);
    return NULL;
}

static int32_t start_client(connections_rdp *rdp)
{
    pthread_t thread;
    retain(rdp);
    if (pthread_create(&thread, NULL, run, rdp) != 0) {
        release(rdp);
        return 0;
    }
    pthread_detach(thread);
    return 1;
}

static void stop_client(connections_rdp *rdp)
{
    if (atomic_exchange(&rdp->stop, 1))
        return;
    freerdp_abort_connect_context(rdp->context);
    SetEvent(rdp->wake);
}

static void close_client(connections_rdp *rdp)
{
    stop_client(rdp);
    release(rdp);
}

static int32_t descriptor_of(connections_rdp *rdp)
{
    return rdp->notice;
}

static struct event *take_event(connections_rdp *rdp)
{
    pthread_mutex_lock(&rdp->lock);
    struct event *event = rdp->events;
    if (event != NULL) {
        rdp->events = event->next;
        if (rdp->events == NULL)
            rdp->last_event = NULL;
        if (event->kind == CONNECTIONS_RDP_FRAME)
            rdp->frame_waiting = 0;
    }
    pthread_mutex_unlock(&rdp->lock);
    return event;
}

static int32_t next_event(connections_rdp *rdp)
{
    uint64_t count;
    ssize_t taken = read(rdp->notice, &count, sizeof count);
    (void)taken;
    for (;;) {
        struct event *event = take_event(rdp);
        if (event == NULL)
            return CONNECTIONS_RDP_NOTHING;
        if (event->kind != CONNECTIONS_RDP_CLOSED && atomic_load(&rdp->stop)) {
            free_event(event);
            continue;
        }
        free_event(rdp->current);
        rdp->current = event;
        return event->kind;
    }
}

static int32_t reason_of(connections_rdp *rdp)
{
    return rdp->current != NULL ? rdp->current->reason : CONNECTIONS_RDP_CLOSED_OK;
}

static const char *text_of(connections_rdp *rdp)
{
    return rdp->current != NULL && rdp->current->text != NULL ? rdp->current->text : "";
}

static const char *pending_of(connections_rdp *rdp)
{
    pthread_mutex_lock(&rdp->lock);
    free(rdp->shown_pending);
    rdp->shown_pending = copy_of(rdp->pending);
    pthread_mutex_unlock(&rdp->lock);
    return rdp->shown_pending;
}

static int32_t width_of(connections_rdp *rdp)
{
    pthread_mutex_lock(&rdp->lock);
    int32_t width = rdp->width;
    pthread_mutex_unlock(&rdp->lock);
    return width;
}

static int32_t height_of(connections_rdp *rdp)
{
    pthread_mutex_lock(&rdp->lock);
    int32_t height = rdp->height;
    pthread_mutex_unlock(&rdp->lock);
    return height;
}

static int32_t copy_screen(connections_rdp *rdp, uint8_t *target, uint64_t length, int32_t width, int32_t height, int32_t *area)
{
    int32_t copied = 0;
    pthread_mutex_lock(&rdp->lock);
    rdpGdi *gdi = rdp->context->gdi;
    if (rdp->dirty && gdi != NULL && gdi->primary_buffer != NULL && gdi->width == width && gdi->height == height &&
        length >= (uint64_t)width * (uint64_t)height * 4) {
        int32_t left = between(rdp->left, 0, width), top = between(rdp->top, 0, height);
        int32_t right = between(rdp->right, 0, width), bottom = between(rdp->bottom, 0, height);
        for (int32_t row = top; row < bottom && right > left; row++)
            memcpy(target + (size_t)row * width * 4 + (size_t)left * 4,
                   gdi->primary_buffer + (size_t)row * gdi->stride + (size_t)left * 4, (size_t)(right - left) * 4);
        area[0] = left;
        area[1] = top;
        area[2] = right - left;
        area[3] = bottom - top;
        rdp->dirty = 0;
        copied = right > left && bottom > top;
    }
    pthread_mutex_unlock(&rdp->lock);
    return copied;
}

static void push(connections_rdp *rdp, struct input value)
{
    if (atomic_load(&rdp->stop))
        return;
    struct input *input = malloc(sizeof *input);
    if (input == NULL)
        return;
    *input = value;
    input->next = NULL;
    pthread_mutex_lock(&rdp->lock);
    if (rdp->last_input != NULL)
        rdp->last_input->next = input;
    else
        rdp->inputs = input;
    rdp->last_input = input;
    pthread_mutex_unlock(&rdp->lock);
    SetEvent(rdp->wake);
}

static void send_mouse(connections_rdp *rdp, uint16_t flags, int32_t x, int32_t y)
{
    push(rdp, (struct input){.kind = INPUT_MOUSE, .flags = flags, .x = x, .y = y});
}

static void send_key(connections_rdp *rdp, int32_t down, uint32_t code)
{
    push(rdp, (struct input){.kind = INPUT_KEY, .down = down, .code = code});
}

static void send_unicode(connections_rdp *rdp, int32_t down, uint16_t code)
{
    push(rdp, (struct input){.kind = INPUT_UNICODE, .down = down, .code = code});
}

static void set_clipboard(connections_rdp *rdp, const char *text)
{
    pthread_mutex_lock(&rdp->lock);
    int same = rdp->local_text != NULL && strcmp(rdp->local_text, text) == 0;
    if (!same) {
        free(rdp->local_text);
        rdp->local_text = copy_of(text);
    }
    pthread_mutex_unlock(&rdp->lock);
    if (!same)
        push(rdp, (struct input){.kind = INPUT_CLIPBOARD});
}

static const struct connections_rdp_module table = {
    .abi = CONNECTIONS_RDP_ABI,
    .open = open_client,
    .start = start_client,
    .stop = stop_client,
    .close = close_client,
    .descriptor = descriptor_of,
    .next = next_event,
    .reason = reason_of,
    .text = text_of,
    .pending = pending_of,
    .width = width_of,
    .height = height_of,
    .copy = copy_screen,
    .mouse = send_mouse,
    .key = send_key,
    .unicode = send_unicode,
    .clipboard = set_clipboard,
};

__attribute__((visibility("default"))) const struct connections_rdp_module *connections_rdp_module(void)
{
    return &table;
}
