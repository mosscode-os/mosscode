/* Two MeshCore nodes on a loopback radio: adverts, direct messages with
 * acknowledgement, the public channel, stored identity and contacts. */
#include <string.h>
#include <stdlib.h>
#include <unistd.h>

#include "mc_fs.h"
#include "mc_mesh.h"
#include "mc_radio.h"
#include "mc_settings.h"
#include "mc_tasks.h"
#include "mc_test.h"
#include "mesh_node.h"

using mosscode::Node;
extern "C" void mc_settings_test_fail_identity(bool get, bool set);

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

/* A repeater or room server as MeshCore firmware answers: login (password
 * "geheim", or a guest with ""), status, regions, commands, room posts.
 * Telemetry is the node's own answer. */
class Server : public Node {
public:
    using Node::Node;
    bool room = false;
    int logins = 0;
    char last_command[64] = "";

    /* A post of @p author (4 key bytes) to the client @p to, as a room pushes it. */
    bool pushPost(const uint8_t to[MC_MESH_KEY_LEN], const uint8_t author[4], const char *text)
    {
        ContactInfo *c = lookupContactByPubKey(to, MC_MESH_KEY_LEN);
        if (!c) {
            return false;
        }
        uint8_t d[160];
        uint32_t ts = getRTCClock()->getCurrentTimeUnique();
        memcpy(d, &ts, 4);
        d[4] = TXT_TYPE_SIGNED_PLAIN << 2;
        memcpy(d + 5, author, 4);
        size_t n = strlen(text);
        memcpy(d + 9, text, n);
        mesh::Packet *pkt = createDatagram(PAYLOAD_TYPE_TXT_MSG, c->id, c->getSharedSecret(self_id), d, 9 + n);
        if (!pkt) {
            return false;
        }
        sendDirect(pkt, c->out_path, c->out_path_len == OUT_PATH_UNKNOWN ? 0 : c->out_path_len);
        return true;
    }

protected:
    void reply(mesh::Packet *packet, const mesh::Identity &to, const uint8_t *secret, const uint8_t *data, size_t len)
    {
        if (packet->isRouteFlood()) {
            mesh::Packet *p = createPathReturn(to, secret, packet->path, packet->path_len, PAYLOAD_TYPE_RESPONSE,
                                               data, len);
            if (p) {
                sendFlood(p);
            }
        } else {
            mesh::Packet *p = createDatagram(PAYLOAD_TYPE_RESPONSE, to, secret, data, len);
            if (p) {
                sendDirect(p, nullptr, 0);
            }
        }
    }

    void onAnonDataRecv(mesh::Packet *packet, const uint8_t *secret, const mesh::Identity &sender, uint8_t *data,
                        size_t len) override
    {
        if (packet->getPayloadType() != PAYLOAD_TYPE_ANON_REQ || len < 5) {
            return;
        }
        uint8_t r[64];
        uint32_t now = getRTCClock()->getCurrentTime();
        if (data[4] == 0x01 && !room) { /* regions: only asked directly */
            if (!packet->isRouteDirect()) {
                return;
            }
            memcpy(r, data, 4); /* the tag */
            memcpy(r + 4, &now, 4);
            memcpy(r + 8, "*,de-by,", 8);
            reply(packet, sender, secret, r, 16);
            return;
        }
        data[len] = 0;
        const char *pw = (const char *)data + (room ? 8 : 4);
        bool admin = strcmp(pw, "geheim") == 0;
        if (!admin && pw[0]) {
            return; /* a wrong password: no answer, as MeshCore */
        }
        logins++;
        memcpy(r, &now, 4);
        r[4] = 0;  /* RESP_SERVER_LOGIN_OK */
        r[5] = 0;
        r[6] = admin ? 1 : 0;
        r[7] = admin ? 3 : 0;
        memset(r + 8, 0x55, 4);
        r[12] = 2;
        reply(packet, sender, secret, r, 13);
    }

    uint8_t onContactRequest(const ContactInfo &from, uint32_t ts, const uint8_t *data, uint8_t len,
                             uint8_t *out) override
    {
        if (len >= 1 && data[0] == 0x01) { /* REQ_TYPE_GET_STATUS */
            uint8_t st[56] = {};
            uint16_t mv = 4100, posted = 7;
            uint32_t up = 3600, recv = 123;
            memcpy(st, &mv, 2);
            memcpy(st + 8, &recv, 4);
            memcpy(st + 20, &up, 4);
            if (room) {
                memcpy(st + 48, &posted, 2);
            }
            memcpy(out, &ts, 4);
            memcpy(out + 4, st, room ? 52 : 56);
            return (uint8_t)(4 + (room ? 52 : 56));
        }
        if (len >= 3 && data[0] == 0x05 && data[1] == 0 && data[2] == 0) { /* REQ_TYPE_GET_ACCESS_LIST */
            memcpy(out, &ts, 4);
            memcpy(out + 4, from.id.pub_key, 6); /* the asking admin, then a reader */
            out[10] = 3;
            memset(out + 11, 0xAB, 6);
            out[17] = 1;
            return 18;
        }
        if (len >= 7 && data[0] == 0x06 && data[1] == 0) { /* REQ_TYPE_GET_NEIGHBOURS, version 0 */
            uint16_t total = 3, count = data[2] < 2 ? data[2] : 2;
            uint8_t plen = data[6] < 32 ? data[6] : 32;
            memcpy(out, &ts, 4);
            memcpy(out + 4, &total, 2);
            memcpy(out + 6, &count, 2);
            uint8_t o = 8;
            for (uint16_t i = 0; i < count; i++) {
                uint32_t ago = 60u * (i + 1);
                memset(out + o, 0x10 + i, plen);
                o += plen;
                memcpy(out + o, &ago, 4);
                o += 4;
                out[o++] = (uint8_t)(int8_t)(i ? -20 : 38); /* 9.5 dB, -5 dB */
            }
            return o;
        }
        return Node::onContactRequest(from, ts, data, len, out);
    }

    void onCommandDataRecv(const ContactInfo &from, mesh::Packet *, uint32_t, const char *text) override
    {
        snprintf(last_command, sizeof(last_command), "%s", text);
        ContactInfo *c = lookupContactByPubKey(from.id.pub_key, PUB_KEY_SIZE);
        uint32_t timeout = 0;
        if (c) {
            sendCommandData(*c, getRTCClock()->getCurrentTimeUnique(), 0, TXT_TYPE_CLI_DATA, "v1.18 (Test)", timeout);
        }
    }
};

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
    /* a card after a start without one: the stored messages go first, with new numbers */
    CHECK(a->message(0, &m));
    mc_mesh_message_t newest = m;
    CHECK(a->clearChat(0, nullptr) > 0);
    size_t since = a->messageCount();
    CHECK(a->mergeLog(logbuf, loglen));
    CHECK_EQ(a->messageCount(), since + count > MC_MESH_LOG_MAX ? MC_MESH_LOG_MAX : since + count);
    CHECK(a->logDirty());
    CHECK(a->message(since, &m)); /* the newest stored one, after those since the start */
    CHECK_STR(m.text, newest.text);
    CHECK(m.seq != newest.seq || since == 0);
    for (size_t i = 0; i + 1 < a->messageCount(); i++) { /* numbers stay unique */
        mc_mesh_message_t x, y;
        CHECK(a->message(i, &x));
        for (size_t j = i + 1; j < a->messageCount(); j++) {
            CHECK(a->message(j, &y));
            if (x.seq == y.seq) {
                CHECK_EQ(x.seq, 0u); /* fails with the duplicate */
            }
        }
    }
    CHECK(a->loadLog(logbuf, loglen));
    logbuf[0] = 'X';
    CHECK(!a->loadLog(logbuf, loglen));
    CHECK(!a->mergeLog(logbuf, loglen));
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
    CHECK_EQ(blob_len, 151);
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

    /* a repeater: c and the server d know each other from their adverts */
    static End ed;
    ed.peer = &ec;
    ec.peer = &ed;
    static Server *d = new Server(port(&ed), HOOKS);
    d->start(nullptr, 0, "Turm");
    d->setPosition(52520000, 13405000, true);
    uint8_t kd[MC_MESH_KEY_LEN];
    d->selfKey(kd);
    CHECK(c->advert());
    run(*c, *d, 3000);
    CHECK(d->advert());
    run(*c, *d, 3000);
    uint8_t dpub[32];
    d->selfPub(dpub);
    CHECK_EQ(c->addContactKey(dpub, "Turm", 2), MC_OK); /* it is a repeater */
    CHECK(c->resetPath(kd));
    mc_mesh_remote_t rm;
    mc_mesh_session_t ss;
    CHECK(!c->session(kd, &ss));

    /* login: a wrong password gets no answer, the right one admin rights */
    CHECK_EQ(c->login(kd, "falsch"), MC_OK);
    c->remote(&rm);
    CHECK_EQ(rm.kind, MC_MESH_REMOTE_LOGIN);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_WAITING);
    run(*c, *d, 30000);
    c->remote(&rm);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_NO_ANSWER);
    CHECK_EQ(c->login(kd, "geheim"), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK(rm.admin);
    CHECK_EQ(rm.permissions, 3);
    CHECK_EQ(rm.fw_level, 2);
    CHECK(rm.their_time > 0);
    CHECK(c->session(kd, &ss) && ss.admin);
    CHECK_EQ(d->logins, 1);
    CHECK_EQ(c->login(unknown, ""), MC_ERR_NOT_FOUND);
    CHECK_EQ(c->login(kb, ""), MC_ERR_INVALID_ARG); /* Bert is a chat */

    /* status */
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_STATUS), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.kind, MC_MESH_REMOTE_STATUS);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK_EQ(rm.status.battery_mv, 4100);
    CHECK_EQ(rm.status.packets_recv, 123u);
    CHECK_EQ(rm.status.uptime_secs, 3600u);

    /* telemetry: battery and the shared position (Cayenne LPP) */
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_TELEMETRY), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK_EQ(rm.n, 2);
    CHECK_EQ(rm.readings[0].type, 116);
    CHECK_EQ(rm.readings[0].v[0], 371); /* 3.71 V */
    CHECK_EQ(rm.readings[1].type, 136);
    CHECK_EQ(rm.readings[1].n, 3);
    CHECK_EQ(rm.readings[1].v[0], 525200); /* 52.52° in 0.0001° */
    CHECK_EQ(rm.readings[1].v[1], 134050);
    /* southern and western positions come back signed */
    d->setPosition(-33860000, 151210000, true);
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_TELEMETRY), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.readings[1].v[0], -338600);
    d->setPosition(0, 0, false);

    /* regions: asked along the path learned above */
    mc_mesh_contact_info_t di;
    CHECK(c->contactInfo(kd, &di) && di.path_len == 0);
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_REGIONS), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.kind, MC_MESH_REMOTE_REGIONS);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK_STR(rm.text, "*,de-by");
    CHECK(c->resetPath(kd));
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_REGIONS), MC_ERR_INVALID_STATE);
    CHECK_EQ(c->request(kd, 9), MC_ERR_INVALID_ARG);

    /* access list (as admin) and neighbours */
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_ACCESS), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.kind, MC_MESH_REMOTE_ACCESS);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK_EQ(rm.n_peers, 2);
    uint8_t kc_acl[MC_MESH_KEY_LEN];
    c->selfKey(kc_acl);
    CHECK_EQ(memcmp(rm.peers[0].key, kc_acl, MC_MESH_KEY_LEN), 0);
    CHECK_EQ(rm.peers[0].permissions, 3);
    CHECK_EQ(rm.peers[1].key[0], 0xAB);
    CHECK_EQ(rm.peers[1].permissions, 1);
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_NEIGHBOURS), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.kind, MC_MESH_REMOTE_NEIGHBOURS);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK_EQ(rm.total, 3);
    CHECK_EQ(rm.n_peers, 2);
    CHECK_EQ(rm.peers[0].key[0], 0x10);
    CHECK_EQ(rm.peers[0].heard_secs, 60u);
    CHECK_EQ(rm.peers[0].snr_x4, 38);
    CHECK_EQ(rm.peers[1].key[5], 0x11);
    CHECK_EQ(rm.peers[1].heard_secs, 120u);
    CHECK_EQ(rm.peers[1].snr_x4, -20);

    /* a command: command and reply are console lines, not chat messages */
    CHECK_EQ(c->command(kd, "ver"), MC_OK);
    CHECK(c->message(0, &m));
    CHECK(m.flags & MC_MESH_MSGF_CLI);
    CHECK_EQ(m.state, MC_MESH_MSG_SENT);
    run(*c, *d, 5000);
    CHECK_STR(d->last_command, "ver");
    CHECK(c->message(0, &m));
    CHECK_EQ(m.state, MC_MESH_MSG_IN);
    CHECK(m.flags & MC_MESH_MSGF_CLI);
    CHECK(!(m.flags & MC_MESH_MSGF_UNREAD));
    CHECK_STR(m.text, "v1.18 (Test)");
    CHECK(c->logout(kd));
    CHECK(!c->session(kd, &ss));
    CHECK(!c->logout(kd));

    /* a room: login as guest, then its posts come with their author */
    d->room = true;
    CHECK_EQ(c->addContactKey(dpub, "Raum", 3), MC_OK);
    CHECK_EQ(c->login(kd, ""), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_DONE);
    CHECK(!rm.admin);
    uint8_t kc_now[MC_MESH_KEY_LEN];
    c->selfKey(kc_now);
    CHECK(d->pushPost(kc_now, kb, "Hallo Raum"));
    run(*c, *d, 5000);
    CHECK(c->message(0, &m));
    CHECK_STR(m.text, "Hallo Raum");
    CHECK_STR(m.peer, "Bert"); /* the author, known by his key */
    CHECK(m.flags & MC_MESH_MSGF_ROOM);
    CHECK(m.flags & MC_MESH_MSGF_UNREAD);
    CHECK_EQ(memcmp(m.key, kd, MC_MESH_KEY_LEN), 0); /* in the room's chat */
    const uint8_t stranger[4] = {0xDE, 0xAD, 0xBE, 0xEF};
    CHECK(d->pushPost(kc_now, stranger, "Wer bin ich?"));
    run(*c, *d, 5000);
    CHECK(c->message(0, &m));
    CHECK_STR(m.peer, "DEADBEEF");
    /* the room's sync time is kept with the contacts */
    CHECK_EQ(c->request(kd, MC_MESH_REMOTE_STATUS), MC_OK);
    run(*c, *d, 5000);
    c->remote(&rm);
    CHECK_EQ(rm.status.posted, 7);
    static uint8_t cblob[32 * 151];
    size_t clen = c->saveContacts(cblob, sizeof(cblob));
    CHECK_EQ(clen % 151, 0u);

    /* a scope: floods carry a transport code, the other end still hears them */
    c->setScope("de-by");
    CHECK_EQ(c->sendChannel(0, "Im Bereich"), MC_OK);
    run(*c, *d, 5000);
    CHECK(d->message(0, &m));
    CHECK_STR(m.text, "Im Bereich");
    uint16_t node_code = c->lastTransportCode();
    CHECK(node_code != 0);
    /* a channel with its own scope, or none, wins over the node's */
    c->setChannelScope(0, "*");
    CHECK_EQ(c->sendChannel(0, "Ohne Bereich"), MC_OK);
    CHECK_EQ(c->lastTransportCode(), 0);
    c->setChannelScope(0, "#de-he");
    CHECK_EQ(c->sendChannel(0, "In Hessen"), MC_OK);
    CHECK(c->lastTransportCode() != 0);
    run(*c, *d, 5000);
    CHECK(d->message(0, &m));
    CHECK_STR(m.text, "In Hessen");
    c->setChannelScope(0, "");
    c->setScope("");
    CHECK_EQ(c->sendChannel(0, "Wieder ohne"), MC_OK);
    CHECK_EQ(c->lastTransportCode(), 0);
    c->setChannelScope(0, "de-by"); /* a channel scope also without one of the node */
    CHECK_EQ(c->sendChannel(0, "Nur Kanal"), MC_OK);
    CHECK(c->lastTransportCode() != 0);
    c->setChannelScope(0, "");
    run(*c, *d, 5000);

    /* another identity (an import): the contacts stay, logins end */
    size_t had_contacts = c->contactCount();
    uint8_t bad[64] = {};
    CHECK(!c->replaceIdentity(bad, cblob, sizeof(cblob)));
    CHECK_EQ(c->login(kd, ""), MC_OK);
    run(*c, *d, 5000);
    CHECK(c->session(kd, &ss));
    static End eg;
    static Node *g = new Node(port(&eg), HOOKS); /* only for a valid new key */
    g->start(nullptr, 0, "Neu");
    uint8_t gid[128];
    CHECK(g->identity(gid, sizeof(gid)) >= 64);
    CHECK(c->replaceIdentity(gid, cblob, sizeof(cblob)));
    uint8_t kc2[MC_MESH_KEY_LEN], kg[MC_MESH_KEY_LEN];
    c->selfKey(kc2);
    g->selfKey(kg);
    CHECK_EQ(memcmp(kc2, kg, MC_MESH_KEY_LEN), 0);
    CHECK_EQ(c->contactCount(), had_contacts);
    CHECK(!c->session(kd, &ss));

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

/* ---- the service: export, import, scope -------------------------------------- */

namespace {

mc_err_t silent_start(void *, const mc_radio_config_t *)
{
    return MC_OK;
}
int silent_recv(void *, uint8_t *, int, float *, float *)
{
    return 0;
}
mc_err_t silent_send(void *, const uint8_t *, int)
{
    return MC_OK;
}
bool silent_done(void *)
{
    return true;
}

bool has_channel(const char *name)
{
    mc_mesh_channel_t ch;
    for (uint8_t s = 0; s < MC_MESH_CHANNELS; s++) {
        if (mc_mesh_channel_get(s, &ch) == MC_OK && strcmp(ch.name, name) == 0) {
            return true;
        }
    }
    return false;
}

} // namespace

extern "C" void test_mesh_service(void)
{
    char sd[] = "/tmp/mc_mesh_retry_XXXXXX";
    CHECK(mkdtemp(sd) != nullptr);
    CHECK_EQ(mc_fs_mount("sd", sd), MC_OK);
    /* A file in place of the mesh directory forces the first log save to
     * fail. Once removed, the same message must be saved without another
     * message or user action marking the log dirty. */
    CHECK_EQ(mc_fs_write_file("/sd/mesh", "x", 1), MC_OK);
    static const mc_radio_backend_t silent = {nullptr, silent_start, silent_recv, silent_send, silent_done, nullptr};
    CHECK_EQ(mc_radio_init(&silent), MC_OK);
    mc_mesh_config_t cfg = {nullptr, "Moos", nullptr};

    /* A failed read must never be interpreted as a first boot or overwrite
     * the stored key. Invalid persisted lengths also fail closed. */
    uint8_t corrupt[] = {1, 2, 3};
    CHECK_EQ(mc_settings_set("os.mesh", "identity", corrupt, sizeof(corrupt)), MC_OK);
    mc_settings_test_fail_identity(true, false);
    CHECK_EQ(mc_mesh_init(&cfg), MC_ERR_IO);
    CHECK(!mc_mesh_ready());
    uint8_t stored[128] = {};
    size_t stored_len = sizeof(stored);
    CHECK_EQ(mc_settings_get("os.mesh", "identity", stored, &stored_len), MC_OK);
    CHECK(stored_len == sizeof(corrupt) && memcmp(stored, corrupt, sizeof(corrupt)) == 0);
    CHECK_EQ(mc_mesh_init(&cfg), MC_ERR_INVALID_STATE);
    CHECK_EQ(mc_settings_erase("os.mesh", "identity"), MC_OK);

    /* A freshly generated identity is never used before it can be persisted;
     * retry saves the same key, rather than silently generating another. */
    mc_settings_test_fail_identity(false, true);
    CHECK_EQ(mc_mesh_init(&cfg), MC_ERR_IO);
    CHECK(!mc_mesh_ready());
    uint8_t pending_pub[32], saved_pub[32];
    mc_mesh_self_pub(pending_pub);
    stored_len = sizeof(stored);
    CHECK_EQ(mc_settings_get("os.mesh", "identity", stored, &stored_len), MC_ERR_NOT_FOUND);
    mc_settings_test_fail_identity(false, true);
    CHECK_EQ(mc_mesh_restart(), MC_ERR_IO);
    CHECK(!mc_mesh_ready());
    CHECK_EQ(mc_mesh_restart(), MC_OK);
    CHECK(mc_mesh_ready());
    mc_mesh_self_pub(saved_pub);
    CHECK(memcmp(pending_pub, saved_pub, sizeof(saved_pub)) == 0);
    stored_len = sizeof(stored);
    CHECK_EQ(mc_settings_get("os.mesh", "identity", stored, &stored_len), MC_OK);
    CHECK(stored_len == 96 && memcmp(stored + 64, saved_pub, 32) == 0);
    CHECK_EQ(mc_mesh_send_channel(0, "retry persistence"), MC_OK);
    mc_tasks_sleep_ms(4000);
    CHECK_EQ(mc_fs_remove("/sd/mesh"), MC_OK);
    mc_fs_stat_t log_stat;
    mc_err_t log_err = MC_ERR_NOT_FOUND;
    for (int i = 0; i < 60 && log_err != MC_OK; i++) {
        mc_tasks_sleep_ms(100);
        log_err = mc_fs_stat("/sd/mesh/log.bin", &log_stat);
    }
    CHECK_EQ(log_err, MC_OK);

    /* settings with a scope; names MeshCore would not take are refused */
    mc_mesh_prefs_t pr;
    mc_mesh_get_prefs(&pr);
    CHECK_STR(pr.scope, "");
    snprintf(pr.scope, sizeof(pr.scope), "#de-by");
    pr.lat_e6 = 48137000;
    pr.lon_e6 = 11575000;
    pr.share_position = true;
    CHECK_EQ(mc_mesh_set_prefs(&pr), MC_OK);
    snprintf(pr.scope, sizeof(pr.scope), "de by");
    CHECK_EQ(mc_mesh_set_prefs(&pr), MC_ERR_INVALID_ARG);
    snprintf(pr.scope, sizeof(pr.scope), "#");
    CHECK_EQ(mc_mesh_set_prefs(&pr), MC_ERR_INVALID_ARG);
    mc_mesh_get_prefs(&pr);
    CHECK_STR(pr.scope, "#de-by");

    /* something to export */
    CHECK_EQ(mc_mesh_set_name(u8"Moos \"am\" Bach"), MC_OK);
    uint8_t slot = 0;
    CHECK_EQ(mc_mesh_channel_add("#moos", nullptr, &slot), MC_OK);
    mc_mesh_channel_prefs_t cp = {MC_MESH_NOTIFY_MENTIONS, 7, "de-he"};
    CHECK_EQ(mc_mesh_channel_set_prefs(slot, &cp), MC_OK);
    mc_mesh_channel_prefs_t bad = {MC_MESH_NOTIFY_ALL, 0, "de he"}; /* scopes as the node's, or "*" */
    CHECK_EQ(mc_mesh_channel_set_prefs(slot, &bad), MC_ERR_INVALID_ARG);
    snprintf(bad.scope, sizeof(bad.scope), "*");
    CHECK_EQ(mc_mesh_channel_set_prefs(0, &bad), MC_OK);
    CHECK_EQ(mc_mesh_channel_prefs(0, &bad), MC_OK);
    CHECK_STR(bad.scope, "*");
    bad.scope[0] = '\0';
    CHECK_EQ(mc_mesh_channel_set_prefs(0, &bad), MC_OK);
    uint8_t pub[32];
    for (int i = 0; i < 32; i++) {
        pub[i] = (uint8_t)(0x20 + i);
    }
    CHECK_EQ(mc_mesh_contact_add(pub, "Turm", 2), MC_OK);
    CHECK_EQ(mc_mesh_contact_set_flags(pub, MC_MESH_CF_FAVOURITE), MC_OK);
    CHECK_EQ(mc_mesh_block("Spam", true), MC_OK);
    uint8_t self[32];
    mc_mesh_self_pub(self);

    static char json[16 * 1024];
    size_t len = 0;
    CHECK_EQ(mc_mesh_export(json, 16, &len), MC_ERR_BUF_TOO_SMALL);
    CHECK_EQ(json[0], 0); /* nothing half written */
    CHECK_EQ(mc_mesh_export(json, sizeof(json), &len), MC_OK);
    CHECK(len > 100 && strlen(json) == len);
    CHECK(strstr(json, "\"format\": \"mosscode-meshcore\"") != nullptr);
    CHECK(strstr(json, "\"private_key\": \"") != nullptr);
    CHECK(strstr(json, "Moos \\\"am\\\" Bach") != nullptr); /* quotes escaped */
    CHECK(strstr(json, "\"scope\": \"de-he\"") != nullptr);

    /* forget it all, then import: everything is back, the identity stays */
    CHECK_EQ(mc_mesh_contact_remove(pub), MC_OK);
    CHECK_EQ(mc_mesh_channel_remove(slot), MC_OK);
    CHECK_EQ(mc_mesh_channel_prefs(slot, &cp), MC_OK); /* a removed channel's settings go with it */
    CHECK_STR(cp.scope, "");
    CHECK_EQ(cp.keep_days, 0);
    CHECK_EQ(mc_mesh_block("Spam", false), MC_OK);
    pr.scope[0] = '\0';
    pr.share_position = false;
    CHECK_EQ(mc_mesh_set_prefs(&pr), MC_OK);
    CHECK_EQ(mc_mesh_set_name("Anders"), MC_OK);
    mc_mesh_import_t im;
    CHECK_EQ(mc_mesh_import(json, len, &im), MC_OK);
    CHECK(!im.identity); /* the same key */
    CHECK_EQ(im.contacts, 1);
    CHECK_EQ(im.channels, 1);
    char name[MC_MESH_NAME_MAX];
    mc_mesh_get_name(name, sizeof(name));
    CHECK_STR(name, u8"Moos \"am\" Bach");
    mc_mesh_get_prefs(&pr);
    CHECK_STR(pr.scope, "#de-by");
    CHECK(pr.share_position);
    CHECK_EQ(pr.lat_e6, 48137000);
    CHECK(has_channel("#moos"));
    mc_mesh_contact_info_t ci;
    CHECK_EQ(mc_mesh_contact_info(pub, &ci), MC_OK);
    CHECK_STR(ci.name, "Turm");
    CHECK_EQ(ci.type, 2);
    CHECK(ci.flags & MC_MESH_CF_FAVOURITE);
    char blocked[MC_MESH_NAME_MAX];
    CHECK_EQ(mc_mesh_blocked(0, blocked), MC_OK);
    CHECK_STR(blocked, "Spam");
    for (uint8_t s = 0; s < MC_MESH_CHANNELS; s++) {
        mc_mesh_channel_t ch;
        if (mc_mesh_channel_get(s, &ch) == MC_OK && strcmp(ch.name, "#moos") == 0) {
            CHECK_EQ(mc_mesh_channel_prefs(s, &cp), MC_OK);
            CHECK_EQ(cp.notify, MC_MESH_NOTIFY_MENTIONS);
            CHECK_EQ(cp.keep_days, 7);
            CHECK_STR(cp.scope, "de-he");
        }
    }
    /* importing again adds nothing */
    CHECK_EQ(mc_mesh_import(json, len, &im), MC_OK);
    CHECK_EQ(im.channels, 0);

    /* not an export */
    const char *other = "{\"format\": \"x\"}";
    const char *newer = "{\"format\": \"mosscode-meshcore\", \"version\": 2}";
    CHECK_EQ(mc_mesh_import(other, strlen(other), &im), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_mesh_import(newer, strlen(newer), &im), MC_ERR_NOT_SUPPORTED);
    CHECK_EQ(mc_mesh_import("nicht json", 10, &im), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_mesh_import("abc", 3, &im), MC_ERR_INVALID_ARG); /* hex, but not 64 bytes */

    /* only a private key (as the MeshCore app exports it): a new identity */
    const char *pk = strstr(json, "\"private_key\": \"") + 16;
    char key_hex[129];
    memcpy(key_hex, pk, 128);
    key_hex[128] = '\0';
    /* another key: change byte 1 (byte 0 is clamped); a few keys MeshCore
     * refuses (public key starting with 00 or FF), so try until one fits */
    const char orig = key_hex[2];
    mc_err_t ierr = MC_ERR_INVALID_ARG;
    mc_settings_test_fail_identity(false, true);
    for (const char *h = "0123456789abcdef"; *h && ierr == MC_ERR_INVALID_ARG; h++) {
        if (*h != orig) {
            key_hex[2] = *h;
            ierr = mc_mesh_import(key_hex, 128, &im);
        }
    }
    CHECK_EQ(ierr, MC_ERR_IO);
    CHECK(!im.identity);
    uint8_t failed_pub[32];
    mc_mesh_self_pub(failed_pub);
    CHECK(memcmp(failed_pub, self, sizeof(failed_pub)) == 0);
    CHECK_EQ(mc_mesh_import(key_hex, 128, &im), MC_OK);
    CHECK(im.identity);
    uint8_t now_pub[32];
    mc_mesh_self_pub(now_pub);
    CHECK(memcmp(now_pub, self, 32) != 0);
    CHECK_EQ(mc_mesh_contact_info(pub, &ci), MC_OK); /* contacts stay */
    /* and back: the export's key restores the old identity */
    CHECK_EQ(mc_mesh_import(json, len, &im), MC_OK);
    CHECK(im.identity);
    mc_mesh_self_pub(now_pub);
    CHECK_EQ(memcmp(now_pub, self, 32), 0);
    memset(json, 0, sizeof(json));

    /* remote requests need a known contact */
    uint8_t nobody[MC_MESH_KEY_LEN] = {9, 9, 9, 9, 9, 9};
    CHECK_EQ(mc_mesh_request(nobody, MC_MESH_REMOTE_STATUS), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_mesh_login(pub, "viel zu langes passwort"), MC_ERR_INVALID_ARG);
    CHECK_EQ(mc_mesh_login(pub, "x"), MC_OK);
    mc_mesh_remote_t rm;
    CHECK_EQ(mc_mesh_remote(&rm), MC_OK);
    CHECK_EQ(rm.state, MC_MESH_REMOTE_WAITING);
    CHECK_EQ(mc_mesh_command(pub, "ver"), MC_OK);
    size_t before = mc_mesh_contact_count();
    CHECK(before > 0);
    CHECK_EQ(mc_mesh_stop(), MC_OK);

    /* contacts move from NVS to the flash volume once it is there */
    char flash[] = "/tmp/mc_mesh_flash_XXXXXX";
    CHECK(mkdtemp(flash) != nullptr);
    CHECK_EQ(mc_fs_mount("flash", flash), MC_OK);
    uint8_t probe[8];
    size_t plen = sizeof(probe);
    mc_err_t pe = mc_settings_get("os.mesh", "contacts", probe, &plen);
    CHECK(pe == MC_OK || pe == MC_ERR_BUF_TOO_SMALL);
    CHECK_EQ(mc_mesh_restart(), MC_OK);
    CHECK_EQ(mc_mesh_stop(), MC_OK); /* stores what is dirty */
    mc_fs_stat_t cst;
    CHECK_EQ(mc_fs_stat("/flash/mesh/contacts.bin", &cst), MC_OK);
    plen = sizeof(probe);
    CHECK_EQ(mc_settings_get("os.mesh", "contacts", probe, &plen), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_mesh_restart(), MC_OK);
    CHECK_EQ(mc_mesh_contact_count(), before);
    CHECK_EQ(mc_mesh_stop(), MC_OK);
    CHECK_EQ(mc_mesh_erase_data(), MC_OK);
    CHECK_EQ(mc_fs_stat("/flash/mesh/contacts.bin", &cst), MC_ERR_NOT_FOUND);
    CHECK_EQ(mc_fs_remove("/flash/mesh"), MC_OK);
    mc_fs_unmount("flash");
    CHECK_EQ(rmdir(flash), 0);
    CHECK_EQ(mc_fs_remove_tree("/sd/mesh"), MC_OK); /* the log went with the data */
    mc_fs_unmount("sd");
    CHECK_EQ(rmdir(sd), 0);
}
