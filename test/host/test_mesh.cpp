/* Two MeshCore nodes on a loopback radio: adverts, direct messages with
 * acknowledgement, the public channel, stored identity and contacts. */
#include <string.h>

#include "mc_test.h"
#include "mesh_node.h"

using mosscode::Node;

namespace {

uint32_t g_now = 1000; /* fake milliseconds, the test advances them */
bool g_link = true;    /* false: packets are lost */
int g_drop = 0;        /* this many next packets are lost */
bool g_echo = false;   /* every packet also comes back to its sender (as from a repeater) */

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
    if (g_drop > 0) {
        g_drop--;
        return true;
    }
    if (g_link && p->count < 8) {
        memcpy(p->inbox[p->count], data, (size_t)len);
        p->inbox_len[p->count++] = len;
    }
    if (g_echo && e->count < 8) {
        memcpy(e->inbox[e->count], data, (size_t)len);
        e->inbox_len[e->count++] = len;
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
int g_new_contacts;

void on_new_contact(void *, const char *)
{
    g_new_contacts++;
}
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

uint16_t battery(void *)
{
    return 3712;
}

mosscode::RadioPort port(End *e)
{
    return {e, ep_recv, ep_send, ep_done, nullptr, ep_airtime, ep_sf};
}

const mosscode::NodeHooks HOOKS = {nullptr, on_contacts, on_message, now_ms, epoch, on_new_contact, nullptr, battery};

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
    CHECK_EQ(g_new_contacts, 2);

    /* a direct message arrives and is confirmed */
    CHECK_EQ(b->send(ka, "Hallo Anna, Grüße vom Bach"), MC_OK);
    run(*a, *b, 5000);
    mc_mesh_message_t m;
    CHECK(a->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_IN);
    CHECK_STR(m.peer, "Bert");
    CHECK_STR(m.text, "Hallo Anna, Grüße vom Bach");
    CHECK_EQ(m.channel, MC_MESH_DIRECT);
    CHECK(m.flags & MC_MESH_MSGF_UNREAD);
    CHECK_EQ(m.hops, 0);   /* a neighbour */
    CHECK_EQ(m.snr_x4, 40); /* 10 dB */
    a->markRead(MC_MESH_DIRECT, kb);
    CHECK(a->message(0, &m) && !(m.flags & MC_MESH_MSGF_UNREAD));
    CHECK(b->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_DELIVERED);
    CHECK_EQ(m.attempt, 1);
    uint8_t unknown[MC_MESH_KEY_LEN] = {1, 2, 3, 4, 5, 6};

    /* the first send is lost: the retry gets through */
    g_drop = 1;
    CHECK_EQ(b->send(ka, "Zweiter Versuch"), MC_OK);
    run(*a, *b, 15000);
    CHECK(b->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_DELIVERED);
    CHECK_EQ(m.attempt, 2);
    CHECK(a->message(0, &m));
    CHECK_STR(m.text, "Zweiter Versuch");

    /* contact details, favourite and muted, path */
    mc_mesh_contact_info_t ci;
    CHECK(b->contactInfo(ka, &ci));
    CHECK_STR(ci.name, "Anna");
    CHECK_EQ(memcmp(ci.pub, ka, MC_MESH_KEY_LEN), 0);
    CHECK(ci.path_len != 0xFF); /* learned from the messages */
    CHECK(b->setContactFlags(ka, MC_MESH_CF_FAVOURITE | MC_MESH_CF_MUTED | 0x10));
    CHECK_EQ(b->contactFlags(ka), MC_MESH_CF_FAVOURITE | MC_MESH_CF_MUTED); /* other bits stay */
    CHECK(b->resetPath(ka));
    CHECK(b->contactInfo(ka, &ci) && ci.path_len == 0xFF);
    CHECK(!b->contactInfo(unknown, &ci));
    CHECK_EQ(b->send(unknown, "x"), MC_ERR_NOT_FOUND);

    /* public channel */
    CHECK_EQ(a->sendChannel(0, "Hallo alle"), MC_OK);
    run(*a, *b, 5000);
    CHECK(b->message(0, &m));
    CHECK_EQ(m.channel, 0);
    CHECK_STR(m.peer, "Anna");
    CHECK_STR(m.text, "Hallo alle");

    /* repeaters pass it on: counted at the sender */
    g_echo = true;
    CHECK_EQ(a->sendChannel(0, "Wer hört mich?"), MC_OK);
    run(*a, *b, 5000);
    g_echo = false;
    CHECK(a->message(0, &m));
    CHECK_STR(m.text, "Wer hört mich?");
    CHECK(m.repeats >= 1);

    /* a mention, a blocked sender */
    CHECK_EQ(b->sendChannel(0, "@[Anna] kommst du?"), MC_OK);
    run(*a, *b, 5000);
    CHECK(a->message(0, &m));
    CHECK(m.flags & MC_MESH_MSGF_MENTION);
    char blocked[1][MC_MESH_NAME_MAX] = {"Bert"};
    a->setBlocked(blocked, 1);
    size_t before_block = a->messageCount();
    CHECK_EQ(b->sendChannel(0, "nicht zu sehen"), MC_OK);
    run(*a, *b, 5000);
    CHECK_EQ(a->messageCount(), before_block);
    a->setBlocked(blocked, 0);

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
    CHECK_EQ(m.attempt, MC_MESH_ATTEMPTS);
    g_link = true;
    /* sent again by hand: arrives */
    CHECK_EQ(b->resend(m.seq), MC_OK);
    run(*a, *b, 10000);
    CHECK(b->message(0, &m));
    CHECK_STR(m.text, "Hörst du mich?");
    CHECK_EQ(m.state, MC_MESH_MSG_DELIVERED);
    CHECK(a->message(0, &m));
    CHECK_STR(m.text, "Hörst du mich?");

    /* deleting, clearing, the stored log */
    CHECK(a->message(0, &m));
    CHECK(a->deleteMessage(m.seq));
    CHECK(!a->deleteMessage(m.seq));
    static uint8_t logbuf[8 + sizeof(mc_mesh_message_t) * MC_MESH_LOG_MAX];
    size_t loglen = a->saveLog(logbuf, sizeof(logbuf));
    CHECK(loglen > 8);
    size_t count = a->messageCount();
    CHECK(a->clearChat(0, nullptr) > 0);
    CHECK(a->messageCount() < count);
    CHECK(a->loadLog(logbuf, loglen));
    CHECK_EQ(a->messageCount(), count);
    /* retention: only messages older than the limit go */
    CHECK_EQ(a->pruneChannel(0, 1795000000u), 0u);
    CHECK(a->pruneChannel(0, 1795000000u + g_now / 1000u + 1) > 0);
    CHECK(a->messageCount() < count);
    CHECK(a->loadLog(logbuf, loglen));
    logbuf[0] = 'X';
    CHECK(!a->loadLog(logbuf, loglen));
    CHECK_EQ(a->channelRename(sa, "#moos2"), MC_OK);
    CHECK(a->channel(sa, &cha));
    CHECK_STR(cha.name, "#moos2");
    CHECK_EQ(a->channelRename(3, "x"), MC_ERR_NOT_FOUND);
    CHECK(a->advertLocal());
    run(*a, *b, 2000);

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
    CHECK_EQ(blob_len, 147);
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

    /* ping: a flood request finds the path, the answer carries the battery */
    CHECK(c->resetPath(kb));
    CHECK_EQ(c->ping(kb), MC_OK);
    mc_mesh_probe_t pr;
    c->probe(&pr);
    CHECK_EQ(pr.kind, MC_MESH_PROBE_PING);
    CHECK_EQ(pr.state, MC_MESH_PROBE_WAITING);
    run(*c, *b, 5000);
    c->probe(&pr);
    CHECK_EQ(pr.state, MC_MESH_PROBE_DONE);
    CHECK_EQ(memcmp(pr.key, kb, MC_MESH_KEY_LEN), 0);
    CHECK(pr.rtt_ms > 0);
    CHECK_EQ(pr.out_hops, 0);
    CHECK_EQ(pr.battery_mv, 3710);
    CHECK(c->contactInfo(kb, &ci) && ci.path_len == 0); /* the path it found: direct */
    CHECK_EQ(c->ping(unknown), MC_ERR_NOT_FOUND);
    /* no answer */
    g_link = false;
    CHECK_EQ(c->ping(kb), MC_OK);
    run(*c, *b, 30000);
    c->probe(&pr);
    CHECK_EQ(pr.state, MC_MESH_PROBE_NO_ANSWER);
    g_link = true;

    /* a path set by hand */
    const uint8_t hops[2] = {0xA1, 0x7F};
    CHECK(c->setPath(kb, hops, 2));
    CHECK(c->contactInfo(kb, &ci) && ci.path_len == 2 && ci.path[0] == 0xA1 && ci.path[1] == 0x7F);
    CHECK(!c->setPath(unknown, hops, 2));
    /* trace needs repeaters on the way: Bert is a direct neighbour that does not repeat */
    CHECK(c->setPath(kb, nullptr, 0));
    CHECK_EQ(c->trace(kb), MC_ERR_INVALID_STATE);
    CHECK(c->resetPath(kb));
    CHECK_EQ(c->trace(kb), MC_ERR_INVALID_STATE);
    CHECK_EQ(c->trace(unknown), MC_ERR_NOT_FOUND);
    /* through a (silent) repeater: no answer in time */
    CHECK(c->setPath(kb, hops, 1));
    CHECK_EQ(c->trace(kb), MC_OK);
    c->probe(&pr);
    CHECK_EQ(pr.kind, MC_MESH_PROBE_TRACE);
    CHECK_EQ(pr.n, 1);
    CHECK_EQ(pr.hash[0], 0xA1);
    run(*c, *b, 10000);
    c->probe(&pr);
    CHECK_EQ(pr.state, MC_MESH_PROBE_NO_ANSWER);
    CHECK(c->resetPath(kb));

    /* contacts added by their key (from a link or a QR code) */
    uint8_t pub[32];
    for (int i = 0; i < 32; i++) {
        pub[i] = (uint8_t)(0x40 + i);
    }
    size_t had = c->contactCount();
    CHECK_EQ(c->addContactKey(pub, "Turm am Hang", 2), MC_OK);
    CHECK_EQ(c->contactCount(), had + 1);
    CHECK(c->contactInfo(pub, &ci));
    CHECK_STR(ci.name, "Turm am Hang");
    CHECK_EQ(ci.type, 2);
    CHECK_EQ(ci.path_len, 0xFF);
    CHECK_EQ(c->addContactKey(pub, "Turm", 2), MC_OK); /* known: renamed */
    CHECK_EQ(c->contactCount(), had + 1);
    CHECK(c->contactInfo(pub, &ci));
    CHECK_STR(ci.name, "Turm");
    CHECK_EQ(c->addContactKey(pub, "x", 7), MC_ERR_INVALID_ARG);
    CHECK_EQ(c->addContactKey(pub, "", 1), MC_ERR_INVALID_ARG);
    CHECK(c->removeContact(pub));

    /* reset (MeshCore removed without its data, then installed again): a new node */
    CHECK(a->contactCount() > 0 && a->messageCount() > 0);
    CHECK(a->channel(sa, &cha));
    a->resetState();
    uint8_t knew[MC_MESH_KEY_LEN];
    a->selfKey(knew);
    CHECK(memcmp(knew, ka, MC_MESH_KEY_LEN) != 0);
    CHECK_EQ(a->contactCount(), 0u);
    CHECK_EQ(a->messageCount(), 0u);
    CHECK(!a->channel(sa, &cha));
    CHECK(a->channel(0, &cha)); /* the public channel stays */
    /* The nodes stay (like the OS node they live for the whole run). */
}
