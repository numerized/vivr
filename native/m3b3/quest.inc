#include <sys/socket.h>
#include <netinet/in.h>

extern "C" uint64_t sceKernelGetProcessTime(void);

#define QUEST_FLAG VIVR_DIR "ps5-fg-quest"
#define QUEST_LOG VIVR_DIR "ps5-quest.txt"
#define QUEST_FLAT_FLAG VIVR_DIR "ps5-fg-quest-flat"
#define QUEST_HZ 60u
#define QUEST_FOV_FLAG VIVR_DIR "ps5-fg-quest-fov"
#define QUEST_FOV_DEFAULT 96.0f
#define QUEST_FOV_KEEP_BELOW 30.0f
#define QUEST_RELAY_PORT 47293
#define QUEST_HELLO_US 500000ull
#define QUEST_STALE_US 500000ull
#define QUEST_FLAG_RECENTER 1u
#define QUEST_TAN_HALF_WIDTH 1.0f
#define QUEST_TAN_HALF_HEIGHT 1.125f

struct quest_packet
{
    char magic[4];
    uint32_t sequence;
    int64_t display_time_ns;
    float orientation[4];
    float position[3];
    uint32_t flags;
};
static_assert(sizeof(quest_packet) == 48, "the head packet the Quest app sends is 48 bytes");

struct quest_head
{
    float pos[3];
    float quat[4];
};

static int g_quest_fd = -2;
static quest_head g_quest_slot[2];
static uint32_t g_quest_live = 0;
static uint32_t g_quest_sequence = 0;
static uint64_t g_quest_packets = 0, g_quest_dropped = 0, g_quest_last_us = 0;
static volatile bool g_quest_recenter = false;
static volatile bool g_quest_on = false;
static volatile bool g_quest_stereo = false;
static volatile float g_quest_fov = QUEST_FOV_DEFAULT;
static bool g_qsbs_ready = false;
static uint64_t g_qsbs_recorded = 0, g_qsbs_shown = 0;

static bool quest_wanted(void)
{
    return sw_on(QUEST_FLAG);
}

static uint64_t g_quest_hello_us = 0;

static bool quest_open(void)
{
    if (g_quest_fd != -2)
        return g_quest_fd >= 0;
    g_quest_fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_quest_fd < 0)
    {
        flog(QUEST_LOG, "quest: no UDP socket (%d, errno %d): head tracking from the Quest stays off\n", g_quest_fd, errno);
        g_quest_fd = -1;
        return false;
    }
    flog(QUEST_LOG, "quest: asking the launcher on 127.0.0.1:%d for the head pose (socket %d)\n", QUEST_RELAY_PORT,
         g_quest_fd);
    return true;
}

static void quest_hello(void)
{
    const uint64_t now = sceKernelGetProcessTime();
    if (g_quest_hello_us && now - g_quest_hello_us < QUEST_HELLO_US)
        return;
    g_quest_hello_us = now;
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_len = sizeof(to);
    to.sin_family = AF_INET;
    to.sin_port = htons(QUEST_RELAY_PORT);
    to.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    static bool s_told = false;
    const ssize_t sent = sendto(g_quest_fd, "QHEL", 4, MSG_DONTWAIT, (const struct sockaddr *)&to, sizeof(to));
    if (sent != 4 && !s_told)
    {
        s_told = true;
        flog(QUEST_LOG, "quest: the hello to the launcher was not sent (%d, errno %d)\n", (int)sent, errno);
    }
}

static void quest_poll(void)
{
    if (g_quest_fd < 0)
        return;
    quest_hello();
    for (int i = 0; i < 32; i++)
    {
        quest_packet p;
        const ssize_t n = recvfrom(g_quest_fd, &p, sizeof(p), MSG_DONTWAIT, nullptr, nullptr);
        if (n < 0)
            return;
        if (n != (ssize_t)sizeof(p) || memcmp(p.magic, "QHP1", 4) != 0)
        {
            g_quest_dropped++;
            continue;
        }
        if (g_quest_packets && (int32_t)(p.sequence - g_quest_sequence) <= 0 && p.sequence != 0u)
        {
            g_quest_dropped++;
            continue;
        }
        if (g_quest_packets == 0)
            flog(QUEST_LOG, "quest: first head packet, sequence %u, quat %.3f %.3f %.3f %.3f, pos %.3f %.3f %.3f\n",
                 (unsigned)p.sequence, (double)p.orientation[0], (double)p.orientation[1], (double)p.orientation[2],
                 (double)p.orientation[3], (double)p.position[0], (double)p.position[1], (double)p.position[2]);
        g_quest_sequence = p.sequence;
        const uint32_t next = __atomic_load_n(&g_quest_live, __ATOMIC_RELAXED) ^ 1u;
        memcpy(g_quest_slot[next].quat, p.orientation, sizeof(p.orientation));
        memcpy(g_quest_slot[next].pos, p.position, sizeof(p.position));
        __atomic_store_n(&g_quest_live, next, __ATOMIC_RELEASE);
        __atomic_store_n(&g_quest_last_us, sceKernelGetProcessTime(), __ATOMIC_RELEASE);
        g_quest_packets++;
        if (p.flags & QUEST_FLAG_RECENTER)
            g_quest_recenter = true;
    }
}

static bool quest_head_now(quest_head *out)
{
    const uint64_t last = __atomic_load_n(&g_quest_last_us, __ATOMIC_ACQUIRE);
    if (last == 0u || sceKernelGetProcessTime() - last > QUEST_STALE_US)
        return false;
    *out = g_quest_slot[__atomic_load_n(&g_quest_live, __ATOMIC_ACQUIRE)];
    return true;
}
