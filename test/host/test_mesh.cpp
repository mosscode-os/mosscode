/* Two MeshCore nodes on a loopback radio: adverts, direct messages with
 * acknowledgement, the public channel, stored identity and contacts. */
#include <string.h>

#include "mc_test.h"
#include "mesh_node.h"

using mosscode::Node;

namespace {

uint32_t g_now = 1000; /* fake milliseconds, the test advances them */
bool g_link = true;    /* false: packets are lost */

/* One end of the loopback: what the other end sent waits here. */
struct End {
    End *peer = nullptr;
    uint8_t inbox[8][256];
    int inbox_len[8] = {};
    int count = 0;
    bool sending = false;
};

int ep_recv(void *ctx, uint8_t *buf, int size, float *rssi, float *snr)
{
    End *e = static_cast<End *>(ctx);
    if (!e->count) {
        return 0;
    }
    int n = e->inbox_len[0] < size ? e->inbox_len[0] : size;
    memcpy(buf, e->inbox[0], (size_t)n);
    memmove(e->inbox, e->inbox + 1, sizeof(e->inbox[0]) * (size_t)(e->count - 1));
    memmove(e->inbox_len, e->inbox_len + 1, sizeof(int) * (size_t)(e->count - 1));
    e->count--;
    *rssi = -60;
    *snr = 10;
    return n;
}

bool ep_send(void *ctx, const uint8_t *data, int len)
{
    End *e = static_cast<End *>(ctx);
    e->sending = true;
    End *p = e->peer;
    if (g_link && p->count < 8) {
        memcpy(p->inbox[p->count], data, (size_t)len);
        p->inbox_len[p->count++] = len;
    }
    return true;
}

bool ep_done(void *ctx)
{
    End *e = static_cast<End *>(ctx);
    bool was = e->sending;
    e->sending = false;
    return was;
}

uint32_t ep_airtime(void *, int len)
{
    return 50 + (uint32_t)len; /* short and fixed, the test does not wait long */
}

uint8_t ep_sf(void *)
{
    return 8;
}

uint32_t now_ms(void *)
{
    return g_now;
}

uint32_t epoch(void *)
{
    return 1795000000u + g_now / 1000u;
}

int g_contacts_changed;
mc_mesh_message_t g_last;
int g_messages;

void on_contacts(void *)
{
    g_contacts_changed++;
}

void on_message(void *, const mc_mesh_message_t *m)
{
    g_last = *m;
    g_messages++;
}

mosscode::RadioPort port(End *e)
{
    return {e, ep_recv, ep_send, ep_done, nullptr, ep_airtime, ep_sf};
}

const mosscode::NodeHooks HOOKS = {nullptr, on_contacts, on_message, now_ms, epoch};

void run(Node &a, Node &b, int ms)
{
    for (int t = 0; t < ms; t += 10) {
        g_now += 10;
        a.loop();
        b.loop();
    }
}

bool find_contact(Node &n, const char *name, mc_mesh_contact_t *out)
{
    for (size_t i = 0; i < n.contactCount(); i++) {
        if (n.contact(i, out) && strcmp(out->name, name) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

extern "C" void test_mesh(void)
{
    static End ea, eb;
    ea.peer = &eb;
    eb.peer = &ea;
    static Node *a = new Node(port(&ea), HOOKS);
    static Node *b = new Node(port(&eb), HOOKS);
    a->start(nullptr, 0, "Anna");
    b->start(nullptr, 0, "Bert");
    uint8_t ka[MC_MESH_KEY_LEN], kb[MC_MESH_KEY_LEN];
    a->selfKey(ka);
    b->selfKey(kb);
    CHECK(memcmp(ka, kb, MC_MESH_KEY_LEN) != 0);

    /* adverts make the nodes known to each other */
    CHECK(a->advert());
    run(*a, *b, 3000);
    CHECK(b->advert());
    run(*a, *b, 3000);
    mc_mesh_contact_t ca, cb;
    CHECK(find_contact(*b, "Anna", &ca));
    CHECK(find_contact(*a, "Bert", &cb));
    CHECK(memcmp(ca.key, ka, MC_MESH_KEY_LEN) == 0);
    CHECK(g_contacts_changed >= 2);

    /* a direct message arrives and is confirmed */
    CHECK_EQ(b->send(ka, "Hallo Anna, Grüße vom Bach"), MC_OK);
    run(*a, *b, 5000);
    mc_mesh_message_t m;
    CHECK(a->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_IN);
    CHECK_STR(m.peer, "Bert");
    CHECK_STR(m.text, "Hallo Anna, Grüße vom Bach");
    CHECK_EQ(m.channel, MC_MESH_DIRECT);
    CHECK(b->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_DELIVERED);
    uint8_t unknown[MC_MESH_KEY_LEN] = {1, 2, 3, 4, 5, 6};
    CHECK_EQ(b->send(unknown, "x"), MC_ERR_NOT_FOUND);

    /* public channel */
    CHECK_EQ(a->sendChannel(0, "Hallo alle"), MC_OK);
    run(*a, *b, 5000);
    CHECK(b->message(0, &m));
    CHECK_EQ(m.channel, 0);
    CHECK_STR(m.peer, "Anna");
    CHECK_STR(m.text, "Hallo alle");

    /* hashtag channel: both find it by its name */
    uint8_t sa = 0, sb = 0;
    CHECK_EQ(a->channelAdd("#moos", nullptr, &sa), MC_OK);
    CHECK_EQ(b->channelAdd("#moos", nullptr, &sb), MC_OK);
    CHECK_EQ(sa, 1);
    mc_mesh_channel_t cha, chb;
    CHECK(a->channel(sa, &cha) && b->channel(sb, &chb));
    CHECK_STR(cha.psk, chb.psk);
    CHECK_STR(cha.name, "#moos");
    uint8_t again = 0;
    CHECK_EQ(a->channelAdd("#moos", nullptr, &again), MC_OK); /* same key: same slot */
    CHECK_EQ(again, sa);
    CHECK_EQ(b->sendChannel(sb, "Moos wächst"), MC_OK);
    run(*a, *b, 5000);
    CHECK(a->message(0, &m));
    CHECK_EQ(m.channel, sa);
    CHECK_STR(m.peer, "Bert");
    CHECK_STR(m.text, "Moos wächst");

    /* private channel: the key is shared by hand */
    uint8_t pa = 0, pb = 0;
    CHECK_EQ(a->channelAdd("Familie", nullptr, &pa), MC_OK);
    mc_mesh_channel_t fam;
    CHECK(a->channel(pa, &fam));
    CHECK_EQ(strlen(fam.psk), 24u); /* 16 bytes */
    CHECK_EQ(b->channelAdd("Fam", fam.psk, &pb), MC_OK);
    CHECK_EQ(a->sendChannel(pa, "Abendessen"), MC_OK);
    run(*a, *b, 5000);
    CHECK(b->message(0, &m));
    CHECK_EQ(m.channel, pb);
    CHECK_STR(m.text, "Abendessen");
    CHECK_EQ(b->channelAdd("x", "kein base64!", nullptr), MC_ERR_INVALID_ARG);
    CHECK_EQ(b->channelAdd("x", "AAAA", nullptr), MC_ERR_INVALID_ARG); /* 3 bytes */
    uint8_t last = 0;
    CHECK_EQ(b->channelAdd("#drei", nullptr, &last), MC_OK);
    CHECK_EQ(b->channelAdd("#vier", nullptr, nullptr), MC_ERR_FULL);

    /* channels survive a restart (stored form) */
    uint8_t chblob[4 * 65];
    size_t chlen = b->saveChannels(chblob, sizeof(chblob));
    CHECK_EQ(chlen, 3u * 65u);

    /* removing a channel hides its messages and frees the slot */
    CHECK_EQ(b->channelRemove(0), MC_ERR_INVALID_ARG);
    CHECK_EQ(b->channelRemove(pb), MC_OK);
    CHECK_EQ(b->channelRemove(pb), MC_ERR_NOT_FOUND);
    CHECK(b->message(0, &m));
    CHECK_EQ(m.channel, MC_MESH_GONE);
    CHECK(!b->channel(pb, &fam));
    b->loadChannels(chblob, chlen);
    CHECK(b->channel(pb, &fam));
    CHECK_STR(fam.name, "Fam");

    /* lost link: no confirmation, the message fails */
    g_link = false;
    CHECK_EQ(b->send(ka, "Hörst du mich?"), MC_OK);
    run(*a, *b, 30000);
    CHECK(b->message(0, &m));
    CHECK_STR(m.text, "Hörst du mich?");
    CHECK_EQ(m.state, MC_MESH_MSG_FAILED);
    g_link = true;

    /* forgetting a contact */
    size_t before = b->contactCount();
    CHECK(b->removeContact(ka));
    CHECK_EQ(b->contactCount(), before - 1);
    CHECK(!find_contact(*b, "Anna", &ca));
    CHECK(!b->removeContact(ka));
    CHECK(a->advert()); /* it comes back with the next advert */
    run(*a, *b, 3000);
    CHECK(find_contact(*b, "Anna", &ca));

    /* identity and contacts survive a restart */
    uint8_t id[128], blob[32 * 135];
    size_t id_len = a->identity(id, sizeof(id));
    size_t blob_len = a->saveContacts(blob, sizeof(blob));
    CHECK(id_len >= 64);
    CHECK_EQ(blob_len, 135);
    static End ec;
    ec.peer = &eb;
    static Node *c = new Node(port(&ec), HOOKS);
    c->start(id, id_len, "Anna");
    c->loadContacts(blob, blob_len);
    uint8_t kc[MC_MESH_KEY_LEN];
    c->selfKey(kc);
    CHECK(memcmp(kc, ka, MC_MESH_KEY_LEN) == 0);
    CHECK(find_contact(*c, "Bert", &cb));
    CHECK(memcmp(cb.key, kb, MC_MESH_KEY_LEN) == 0);

    /* the restored node can still talk to Bert */
    eb.peer = &ec;
    CHECK_EQ(c->send(kb, "Wieder da"), MC_OK);
    run(*c, *b, 5000);
    CHECK(b->message(0, &m));
    CHECK_STR(m.text, "Wieder da");
    CHECK(c->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_DELIVERED);
    CHECK(g_messages > 0);
    /* The nodes stay (like the OS node they live for the whole run). */
}
