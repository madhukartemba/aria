#include "home_core.h"

#include <string.h>

static bool ends(const char *s, size_t n)
{
    return memchr(s, 0, n) != NULL;
}

static bool is_id(const char *s)
{
    return strlen(s) == 12 && strspn(s, "0123456789ABCDEF") == 12;
}

static home_peer_t *peer(home_t *h, const char *id, const char *name, uint32_t ip, int64_t now)
{
    if (!is_id(id) || !strcmp(id, h->me.id)) return NULL;
    int i = 0;
    while (i < h->n && strcmp(h->peer[i].id, id)) i++;
    if (i == HOME_MAX) return NULL;
    home_peer_t *p = &h->peer[i];
    if (i == h->n) {
        h->n++;
        *p = (home_peer_t){0};
        strcpy(p->id, id);
        p->told = now - HOME_RARE_US;   // at once
    }
    strncpy(p->name, name, sizeof(p->name) - 1);
    p->name[sizeof(p->name) - 1] = '\0';
    p->ip = ip;
    p->seen = now;
    return p;
}

void home_joined(home_t *h, int64_t now)
{
    h->since = now;
    h->nobody = 0;
}

void home_found(home_t *h, const char *id, const char *name, uint32_t ip, int64_t now)
{
    peer(h, id, name, ip, now);
}

bool home_heard(home_t *h, const void *packet, int len, uint32_t ip, int64_t now)
{
    hello_t m;
    if (len < (int)sizeof(m)) return false;
    memcpy(&m, packet, sizeof(m));
    if (m.magic[0] != 'A' || m.magic[1] != 'H' || m.version != 1 || !ends(m.id, sizeof(m.id)) || !ends(m.name, sizeof(m.name))) {
        return false;
    }
    home_peer_t *p = peer(h, m.id, m.name, ip, now);
    if (!p) return false;
    p->flags = m.flags;
    p->rssi = m.rssi;
    p->heard = m.flags & HELLO_BYE ? 0 : now;
    return m.flags & HELLO_ASK;
}

static bool rare(const home_t *h, const home_peer_t *p)
{
    return (h->me.flags | p->flags) & HELLO_PLAYS;
}

// Since when nothing has been heard that should have been
static int64_t last(const home_t *h, const home_peer_t *p)
{
    return !rare(h, p) && p->eased > p->heard ? p->eased : p->heard;
}

static bool alive(const home_t *h, const home_peer_t *p, int64_t now)
{
    return p->heard && now - last(h, p) < (rare(h, p) ? HOME_RARE_ALIVE_US : HOME_ALIVE_US);
}

uint32_t home_tell(home_t *h, int64_t now)
{
    for (int i = 0; i < h->n; i++) {
        home_peer_t *p = &h->peer[i];
        if (now - p->told >= (rare(h, p) ? HOME_RARE_US : HOME_HELLO_US)) {
            p->told = now;
            return p->ip;
        }
    }
    return 0;
}

void home_news(home_t *h, int64_t now)
{
    for (int i = 0; i < h->n; i++) h->peer[i].told = now - HOME_RARE_US;
}

void home_plays(home_t *h, bool plays, int64_t now)
{
    if (plays == !!(h->me.flags & HELLO_PLAYS)) return;
    h->me.flags ^= HELLO_PLAYS;
    home_news(h, now);
}

uint32_t home_ask(home_t *h, int64_t now)
{
    for (int i = 0; i < h->n; i++) {
        home_peer_t *p = &h->peer[i];
        if (alive(h, p, now) && now - last(h, p) > (rare(h, p) ? HOME_RARE_QUIET_US : HOME_QUIET_US) && now - p->asked >= HOME_ASK_US) {
            p->asked = now;
            return p->ip;
        }
    }
    return 0;
}

void home_hello(const home_t *h, hello_t *out)
{
    *out = (hello_t){.magic = {'A', 'H'}, .version = 1, .flags = h->me.flags, .rssi = h->me.rssi};
    memcpy(out->id, h->me.id, sizeof(out->id));
    memcpy(out->name, h->me.name, sizeof(out->name));
}

void home_forget(home_t *h, int64_t now, int64_t after)
{
    for (int i = 0; i < h->n;) {
        if (now - h->peer[i].seen > after) h->peer[i] = h->peer[--h->n];
        else i++;
    }
}

// Reception in steps, or two that are about as good would change places all the time
static int reception(const home_peer_t *p)
{
    return p->rssi >= -65 ? 2 : p->rssi >= -75 ? 1 : 0;
}

static bool better(const home_peer_t *a, const home_peer_t *b)
{
    if (reception(a) != reception(b) && (!reception(a) || !reception(b))) return reception(a) > reception(b);
    if ((a->flags ^ b->flags) & HELLO_BUSY) return !(a->flags & HELLO_BUSY);
    if (reception(a) != reception(b)) return reception(a) > reception(b);
    return strcmp(a->id, b->id) < 0;
}

home_step_t home_step(home_t *h, int64_t now)
{
    const home_peer_t *holder = NULL;
    int before = 0;
    for (int i = 0; i < h->n; i++) {
        home_peer_t *p = &h->peer[i];
        if (!alive(h, p, now)) continue;
        if (rare(h, p)) p->eased = now;
        if ((p->flags & HELLO_HOLDS) && (!holder || strcmp(p->id, holder->id) < 0)) holder = p;
        before += better(p, &h->me);
    }
    if (h->me.flags & HELLO_HOLDS) {
        // Two of them: after a restart of the router, say. The ID decides, since that never changes.
        if (holder && strcmp(holder->id, h->me.id) < 0) {
            h->me.flags &= ~HELLO_HOLDS;
            h->rival = false;
            h->nobody = 0;
            return HOME_LEAVE;
        }
        const bool gone = h->rival && !holder;
        h->rival = holder != NULL;
        return gone ? HOME_REPEAT : HOME_STAY;
    }
    if (holder || now - h->since < HOME_FIRST_US) {
        h->nobody = 0;
        return HOME_STAY;
    }
    if (!h->nobody) h->nobody = now;
    if (now - h->nobody < before * HOME_TURN_US) return HOME_STAY;
    h->me.flags |= HELLO_HOLDS;
    h->nobody = 0;
    return HOME_TAKE;
}
