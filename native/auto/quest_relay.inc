#include <poll.h>

#define QUEST_RELAY_IN_PORT 47292
#define QUEST_RELAY_GAME_PORT 47293
#define QUEST_RELAY_LOG VIVR_DIR "ps5-quest-relay.txt"

static void quest_relay_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void quest_relay_log(const char *fmt, ...) {
    FILE *f = fopen(QUEST_RELAY_LOG, "a");
    if (!f)
        return;
    const time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    fprintf(f, "%02d:%02d:%02d ", tm.tm_hour, tm.tm_min, tm.tm_sec);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fclose(f);
}

static int quest_relay_socket(uint32_t address, int port) {
    const int s = socket(AF_INET, SOCK_DGRAM, 0);
    if (s < 0) {
        quest_relay_log("relay: socket error %d\n", errno);
        return -1;
    }
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_len = sizeof(a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(address);
    if (bind(s, (const struct sockaddr *)&a, sizeof(a)) != 0) {
        quest_relay_log("relay: UDP port %d would not bind, error %d\n", port, errno);
        close(s);
        return -1;
    }
    (void)fcntl(s, F_SETFL, O_NONBLOCK);
    return s;
}

static void *quest_relay_thread(void *arg) {
    (void)arg;
    (void)unlink(QUEST_RELAY_LOG);
    const int from_quest = quest_relay_socket(INADDR_ANY, QUEST_RELAY_IN_PORT);
    const int to_game = quest_relay_socket(INADDR_LOOPBACK, QUEST_RELAY_GAME_PORT);
    if (from_quest < 0 || to_game < 0)
        return NULL;
    quest_relay_log("relay: head packets from UDP port %d go to the game through 127.0.0.1:%d\n", QUEST_RELAY_IN_PORT,
                    QUEST_RELAY_GAME_PORT);
    struct sockaddr_in game;
    int have_game = 0;
    unsigned long long received = 0, forwarded = 0;
    time_t next_note = 0;
    for (;;) {
        struct pollfd fds[2] = {{from_quest, POLLIN, 0}, {to_game, POLLIN, 0}};
        (void)poll(fds, 2, 1000);
        for (;;) {
            char hello[16];
            struct sockaddr_in from;
            socklen_t from_len = sizeof(from);
            const ssize_t n = recvfrom(to_game, hello, sizeof(hello), 0, (struct sockaddr *)&from, &from_len);
            if (n < 0)
                break;
            if (n == 4 && memcmp(hello, "QHEL", 4) == 0) {
                if (!have_game || from.sin_port != game.sin_port)
                    quest_relay_log("relay: the game listens on 127.0.0.1:%d\n", (int)ntohs(from.sin_port));
                game = from;
                have_game = 1;
            }
        }
        for (;;) {
            char packet[128];
            const ssize_t n = recvfrom(from_quest, packet, sizeof(packet), 0, NULL, NULL);
            if (n < 0)
                break;
            received++;
            if (have_game && sendto(to_game, packet, (size_t)n, 0, (const struct sockaddr *)&game, sizeof(game)) == n)
                forwarded++;
        }
        const time_t now = time(NULL);
        if (received && now >= next_note) {
            quest_relay_log("relay: %llu head packets received, %llu passed to the game\n", received, forwarded);
            next_note = now + 30;
        }
    }
    return NULL;
}
