#include "mode_plugin.h"
#include "ft8_mode_api.h"
#include "ft8_tx_link.h"
#include <stddef.h>
#include <string.h>

#define STOCK(off, type) ((type)(0x60400000u + (off)))
#define INIT __attribute__((section(".data.ft8")))
#define LOAD(p) __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)
#define MODE(t) ((t) & FT8_LINK_MODE_MASK)
#define SLOT ((void *)MODE_SLOT_BASE)

typedef unsigned (*lock_fn)(void);
typedef void (*unlock_fn)(unsigned);
typedef unsigned (*frame_fn)(const volatile uint16_t *);
typedef size_t (*read_fn)(void *, size_t, size_t, void *);

enum { PCM_SLOTS = 3 };
struct __attribute__((aligned(32))) pcm_ring {
    struct {
        uint32_t first, count;
        int16_t samples[FT8_FRAME_MAX_SAMPLES];
    } slots[PCM_SLOTS];
    unsigned read, write;
    uint32_t sequence;
};
static struct pcm_ring *const ring = (void *)FT8_RADIO_RX_LOW_BASE;
static const struct mode_rx_plugin *const rx = SLOT;
static const struct ft8_mode_plugin *const ft8 = SLOT;
static unsigned wanted INIT = 0, loaded INIT = 0, failed INIT = 0;
static unsigned unavailable INIT = 0;
static unsigned pins INIT = 0, bytes_loaded INIT = 0;
static void *pending_close INIT = NULL;

/* Only these modes use the generic PCM ring and scratch arena. */
static unsigned rx_mode(unsigned mode)
{
    return mode == FT8_LINK_MODE_SSTV || mode == FT8_LINK_MODE_CW;
}

struct mode_header {
    uint32_t magic, abi, mode, size, crc;
};
_Static_assert(sizeof(struct mode_header) == 20, "mode file header size");
_Static_assert(sizeof(struct mode_rx_plugin) == 16, "mode RX ABI");
_Static_assert(sizeof(struct ft8_mode_plugin) == 104, "mode FT8 ABI");
_Static_assert(sizeof(struct ft8_mode_host) == 84, "mode FT8 host ABI");
_Static_assert(sizeof(struct pcm_ring) < FT8_RADIO_RX_LOW_BYTES, "mode RX ring");

void mode_plugin_select(unsigned report)
{
    const unsigned previous = LOAD(&wanted);
    if ((previous & 255u) != report)
        STORE(&wanted, (previous & ~255u) + 256u + report);
}

void mode_plugin_unavailable(void)
{
    STORE(&unavailable, LOAD(&wanted));
}

int mode_plugin_selected(unsigned report)
{
    const unsigned ticket = LOAD(&wanted);
    return MODE(ticket) && (ticket & 255u) == report && LOAD(&loaded) == ticket &&
           LOAD(&unavailable) != ticket;
}

unsigned mode_plugin_status(unsigned mode)
{
    const unsigned ticket = LOAD(&wanted);
    if (MODE(ticket) != mode)
        return MODE_PLUGIN_WAITING;
    return LOAD(&unavailable) == ticket ? MODE_PLUGIN_UNAVAILABLE :
           LOAD(&loaded) == ticket ? MODE_PLUGIN_READY :
           LOAD(&failed) == ticket ? MODE_PLUGIN_ERROR : MODE_PLUGIN_WAITING;
}

int mode_plugin_needs_worker(void)
{
    const unsigned ticket = LOAD(&wanted);
    return pending_close || LOAD(&loaded) || LOAD(&bytes_loaded) ||
           (MODE(ticket) && LOAD(&failed) != ticket && LOAD(&unavailable) != ticket);
}

int mode_plugin_busy(void)
{
    return LOAD(&pins) != 0;
}

int mode_plugin_occupied(void)
{
    return LOAD(&bytes_loaded) != 0;
}

int mode_plugin_pin(unsigned mode)
{
    /* Prevent the worker from withdrawing a slot between lookup and pin. */
    const unsigned irq = STOCK(0xbfa8c, lock_fn)();
    const int ready = mode_plugin_status(mode) == MODE_PLUGIN_READY &&
                      (!rx_mode(mode) || !LOAD(&pins));
    if (ready)
        __atomic_add_fetch(&pins, 1, __ATOMIC_RELAXED);
    STOCK(0xbfaac, unlock_fn)(irq);
    return ready;
}

void mode_plugin_unpin(void)
{
    __atomic_sub_fetch(&pins, 1, __ATOMIC_RELEASE);
}

static uint32_t crc32(uint32_t crc, const void *data, unsigned count)
{
    const uint8_t *p = data;
    while (count--) {
        crc ^= *p++;
        for (unsigned bit = 0; bit < 8; ++bit)
            crc = (crc >> 1) ^ (0xedb88320u & (0u - (crc & 1u)));
    }
    return crc;
}

static void sync_code(unsigned count)
{
    STOCK(0x2fa8, void (*)(void *, unsigned))(SLOT, count);
    STOCK(0x2efc, void (*)(void *, unsigned))(SLOT, count);
}

static int valid_callbacks(unsigned size, unsigned table_size, unsigned start, unsigned end)
{
    const uint32_t *words = SLOT;
    for (unsigned i = start / sizeof(*words); i < end / sizeof(*words); ++i) {
        const uint32_t p = words[i];
        const uint32_t off = (p & ~1u) - MODE_SLOT_BASE;
        if (off < table_size || off > size - ((p & 1) ? 2u : 4u) ||
            (!(p & 1u) && (p & 3u)))
            return 0;
    }
    return 1;
}

static int valid_table(unsigned mode, unsigned size)
{
    if (rx_mode(mode))
        return valid_callbacks(size, sizeof(*rx), 0, sizeof(*rx));

    const struct ft8_arm_api *core = &ft8->core;
    return core->magic == FT8_ARM_MAGIC && core->version == FT8_ARM_VERSION &&
           core->work_bytes == FT8_ARM_WORK_BYTES && core->stack_bytes == FT8_ARM_STACK_BYTES &&
           !core->adif_record && !core->radio && !core->custom &&
           valid_callbacks(size, sizeof(*ft8), 0, offsetof(struct ft8_mode_plugin, core)) &&
           valid_callbacks(size, sizeof(*ft8), offsetof(struct ft8_mode_plugin, core.open),
                           offsetof(struct ft8_mode_plugin, core.adif_record)) &&
           valid_callbacks(size, sizeof(*ft8), offsetof(struct ft8_mode_plugin, core.roll),
                           offsetof(struct ft8_mode_plugin, core.custom));
}

static int close_file(void *file)
{
    const int result = STOCK(0x69e90, int (*)(void *))(file);
    /* The stock wrapper leaves the file open if its FAT scratch acquisition
       fails (-31). Its per-task errno distinguishes this from a closed file. */
    const int held = result && STOCK(0x76694, int (*)(void))() == -31;
    pending_close = held ? file : NULL;
    return result == 0;
}

static int load_slot(unsigned ticket)
{
    const unsigned mode = MODE(ticket);
    const char *path = mode == FT8_LINK_MODE_FT8 ? "I:\\FTX-1\\FT8.BIN" :
                       mode == FT8_LINK_MODE_CW ? "I:\\FTX-1\\CW.BIN" :
                       "I:\\FTX-1\\SSTV.BIN";
    void *file = STOCK(0x6995c, void *(*)(const char *, const char *))(path, "rb");
    if (!file)
        return 0;
    const volatile uint32_t *const state = file;
    const unsigned length = state[0x2c / 4];
    const read_fn read = STOCK(0x6a8f8, read_fn);
    const unsigned abi = rx_mode(mode) ? MODE_PLUGIN_ABI : MODE_PLUGIN_FT8_ABI;
    const unsigned table_size = rx_mode(mode) ? sizeof(*rx) : sizeof(*ft8);
    struct mode_header h;
    int valid = 0;
    if (length >= sizeof(h) + table_size && length <= sizeof(h) + MODE_SLOT_END - MODE_SLOT_BASE &&
        read(&h, 1, sizeof(h), file) == sizeof(h) &&
        h.magic == MODE_PLUGIN_MAGIC && h.abi == abi &&
        h.mode == mode && h.size == length - sizeof(h)) {
        STORE(&bytes_loaded, h.size);
        const uint32_t prefix = crc32(~0u, &h, offsetof(struct mode_header, crc));
        valid = read(SLOT, 1, h.size, file) == h.size && state[0x28 / 4] == length &&
                ~crc32(prefix, SLOT, h.size) == h.crc &&
                valid_table(mode, h.size);
    }
    const int closed = close_file(file);
    return valid && closed;
}

static void discard_slot(void)
{
    if (bytes_loaded) {
        memset(SLOT, 0, bytes_loaded);
        sync_code(bytes_loaded);
        STORE(&bytes_loaded, 0);
    }
}

static void receive_step(void)
{
    const unsigned read = ring->read;
    if (read == LOAD(&ring->write))
        return;
    const unsigned index = read % PCM_SLOTS;
    rx->receive(ring->slots[index].samples, ring->slots[index].count, ring->slots[index].first);
    STORE(&ring->read, read + 1);
}

void mode_plugin_service(void)
{
    /* Single caller, the resident worker, after the FT8 lease and DMA drain. */
    if (pending_close) {
        close_file(pending_close);
        if (pending_close)
            return;
    }
    const unsigned selection = LOAD(&wanted);
    const unsigned ticket = LOAD(&unavailable) == selection ? 0 : selection;
    const unsigned current = LOAD(&loaded);
    if (current == ticket) {
        if (rx_mode(MODE(current)) && mode_plugin_pin(MODE(current))) {
            receive_step();
            receive_step();
            mode_plugin_unpin();
        }
        return;
    }
    if (current) {
        /* Changing wanted blocks new pins. Keep the old module published
           until every already-pinned draw or input callback has returned. */
        if (mode_plugin_busy())
            return;
        STORE(&loaded, 0);
        if (rx_mode(MODE(current)))
            rx->close();
        else
            ft8->close();
        discard_slot();
    }
    if (!MODE(ticket) || LOAD(&failed) == ticket)
        return;
    if (!load_slot(ticket)) {
        discard_slot();
        STORE(&failed, ticket);
        return;
    }
    if (ticket != LOAD(&wanted) || ticket == LOAD(&unavailable)) {
        discard_slot();
        return;
    }
    sync_code(bytes_loaded);
    if (rx_mode(MODE(ticket))) {
        ring->read = ring->write = ring->sequence = 0;
        rx->open(ring + 1, FT8_RADIO_RX_LOW_BYTES - sizeof(*ring));
    } else
        ft8->open(&ft8_mode_host);
    STORE(&loaded, ticket);
}

int mode_plugin_draw(uint16_t *frame, unsigned stride)
{
    const unsigned mode = MODE(LOAD(&wanted));
    if (!rx_mode(mode) || !mode_plugin_pin(mode))
        return 0;
    rx->draw(frame, stride);
    mode_plugin_unpin();
    return 1;
}

unsigned mode_plugin_capture(const volatile uint16_t *frame, unsigned *metadata)
{
    const unsigned mode = MODE(LOAD(&wanted));
    if (!rx_mode(mode) || mode_plugin_status(mode) != MODE_PLUGIN_READY)
        return 0;
    /* IRQ only queues a bounded copy. No call can enter the plugin here. */
    STOCK(0x3000, void (*)(const volatile void *, size_t))(
        frame, (FT8_FRAME_MAX_SAMPLES + 2) * sizeof(*frame));
    *metadata = STOCK(0x450b4, frame_fn)(frame);
    const unsigned count = frame[0];
    if (count && count <= FT8_FRAME_MAX_SAMPLES) {
        const uint32_t first = ring->sequence;
        const unsigned write = ring->write;
        ring->sequence += count;
        if (write - LOAD(&ring->read) < PCM_SLOTS) {
            const unsigned index = write % PCM_SLOTS;
            ring->slots[index].first = first;
            ring->slots[index].count = count;
            for (unsigned i = 0; i < count; ++i)
                ring->slots[index].samples[i] = (int16_t)frame[i + 2];
            STORE(&ring->write, write + 1);
        }
    }
    return 1;
}
