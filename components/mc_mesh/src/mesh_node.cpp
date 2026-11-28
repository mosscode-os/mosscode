#include <stdio.h>
#include <string.h>

#include "mesh_node.h"

namespace mosscode {

/* The public channel every MeshCore device knows. */
static const char PUBLIC_NAME[] = "Public";
static const char PUBLIC_PSK[] = "izOH6cXN6mrJ5e26oRXNcg==";

/* Contacts as stored: pub key, name, type, flags, path length, advert time, path. */
static const size_t CONTACT_RECORD = 32 + 32 + 1 + 1 + 1 + 4 + MAX_PATH_SIZE;
/* Channels as stored: slot, name, secret. */
static const size_t CHANNEL_RECORD = 1 + 32 + 32;

/* ---- base64 (keys of channels) ------------------------------------------- */

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_encode(const uint8_t *in, size_t len, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = (uint32_t)in[i] << 16;
        if (i + 1 < len) {
            v |= (uint32_t)in[i + 1] << 8;
        }
        if (i + 2 < len) {
            v |= in[i + 2];
        }
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = i + 1 < len ? B64[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < len ? B64[v & 63] : '=';
    }
    out[o] = '\0';
}

/* Decoded length, or -1 if @p in is not base64 or longer than @p size. */
static int b64_decode(const char *in, uint8_t *out, size_t size)
{
    uint32_t v = 0;
    int bits = 0;
    size_t n = 0;
    for (const char *c = in; *c && *c != '='; c++) {
        const char *pos = strchr(B64, *c);
        if (!pos || !*c) {
            return -1;
        }
        v = (v << 6) | (uint32_t)(pos - B64);
        bits += 6;
        if (bits >= 8) {
            bits -= 8;
            if (n >= size) {
                return -1;
            }
            out[n++] = (uint8_t)(v >> bits);
        }
    }
    return (int)n;
}

/* ---- radio, clocks ------------------------------------------------------- */

int PortRadio::recvRaw(uint8_t *bytes, int sz)
{
    float rssi = 0, snr = 0;
    int n = _port.recv(_port.ctx, bytes, sz, &rssi, &snr);
    if (n > 0) {
        _rssi = rssi;
        _snr = snr;
    }
    return n > 0 ? n : 0;
}

/* Chance that a packet got through, from its SNR (as MeshCore's RadioLib wrapper). */
float PortRadio::packetScore(float snr, int len)
{
    static const float threshold[] = {-7.5f, -10.0f, -12.5f, -15.0f, -17.5f, -20.0f}; /* SF7..SF12 */
    int sf = _port.sf ? _port.sf(_port.ctx) : 8;
    sf = sf < 7 ? 7 : sf > 12 ? 12 : sf;
    if (snr < threshold[sf - 7]) {
        return 0.0f;
    }
    float score = (snr - threshold[sf - 7]) / 10.0f * (1.0f - len / 256.0f);
    return score < 0.0f ? 0.0f : score > 1.0f ? 1.0f : score;
}

bool PortRadio::startSendRaw(const uint8_t *bytes, int len)
{
    _sending = _port.send(_port.ctx, bytes, len);
    return _sending;
}

bool PortRadio::isSendComplete()
{
    return _port.send_done(_port.ctx);
}

uint32_t MeshTime::getCurrentTime()
{
    uint32_t e = _h.epoch(_h.ctx);
    if (e) {
        return e;
    }
    int64_t t = (int64_t)(_h.now_ms(_h.ctx) / 1000u) + _offset;
    return t > 0 ? (uint32_t)t : 0;
}

void MeshTime::setCurrentTime(uint32_t t)
{
    _offset = (int64_t)t - (int64_t)(_h.now_ms(_h.ctx) / 1000u);
}

/* ---- node ---------------------------------------------------------------- */

Node::Node(const RadioPort &port, const NodeHooks &h)
    : NodeParts(port, h), BaseChatMesh(radio, clock, rng, time, packets, tables)
{
    memset(_log, 0, sizeof(_log));
    snprintf(_name, sizeof(_name), "Mosscode");
}

void Node::start(const uint8_t *id, size_t len, const char *node_name)
{
    if (id && len) {
        self_id.readFrom(id, len);
    } else {
        self_id = mesh::LocalIdentity(&rng);
    }
    setName(node_name);
    BaseChatMesh::begin();
    addChannel(PUBLIC_NAME, PUBLIC_PSK); /* the first slot */
}

size_t Node::identity(uint8_t *out, size_t size)
{
    return self_id.writeTo(out, size);
}

void Node::setName(const char *node_name)
{
    if (node_name && node_name[0]) {
        snprintf(_name, sizeof(_name), "%s", node_name);
    }
}

void Node::selfKey(uint8_t out[MC_MESH_KEY_LEN]) const
{
    memcpy(out, self_id.pub_key, MC_MESH_KEY_LEN);
}

bool Node::advert()
{
    mesh::Packet *pkt = createSelfAdvert(_name);
    if (!pkt) {
        return false;
    }
    sendFlood(pkt);
    return true;
}

void Node::loop()
{
    BaseChatMesh::loop();
    uint32_t now = hooks.now_ms(hooks.ctx);
    for (Pending &p : _pending) {
        if (p.ack && (int32_t)(now - p.deadline) > 0) {
            mc_mesh_message_t *m = findSeq(p.seq);
            if (m && m->state == MC_MESH_MSG_SENT) {
                m->state = MC_MESH_MSG_FAILED;
                logChanged(m);
            }
            p.ack = 0;
        }
    }
}

size_t Node::contactCount()
{
    return (size_t)getNumContacts();
}

bool Node::contact(size_t index, mc_mesh_contact_t *out)
{
    ContactInfo c; /* the first MAX_ANON_CONTACTS slots are reserved */
    if (!getContactByIdx((uint32_t)(index + MAX_ANON_CONTACTS), c)) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", c.name);
    memcpy(out->key, c.id.pub_key, MC_MESH_KEY_LEN);
    out->type = c.type;
    out->hops = c.out_path_len == OUT_PATH_UNKNOWN ? 0xFF : (uint8_t)(c.out_path_len & 63);
    out->heard = c.last_advert_timestamp;
    return true;
}

bool Node::removeContact(const uint8_t key[MC_MESH_KEY_LEN])
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    return c && BaseChatMesh::removeContact(*c);
}

size_t Node::saveContacts(uint8_t *out, size_t size)
{
    size_t n = 0;
    ContactInfo c;
    for (uint32_t i = MAX_ANON_CONTACTS; getContactByIdx(i, c) && n + CONTACT_RECORD <= size; i++) {
        uint8_t *p = out + n;
        memcpy(p, c.id.pub_key, 32);
        memcpy(p + 32, c.name, 32);
        p[64] = c.type;
        p[65] = c.flags;
        p[66] = c.out_path_len;
        memcpy(p + 67, &c.last_advert_timestamp, 4);
        memcpy(p + 71, c.out_path, MAX_PATH_SIZE);
        n += CONTACT_RECORD;
    }
    return n;
}

void Node::loadContacts(const uint8_t *data, size_t len)
{
    for (size_t o = 0; o + CONTACT_RECORD <= len; o += CONTACT_RECORD) {
        const uint8_t *p = data + o;
        ContactInfo c = {};
        c.id = mesh::Identity(p);
        memcpy(c.name, p + 32, 32);
        c.name[31] = '\0';
        c.type = p[64];
        c.flags = p[65];
        c.out_path_len = p[66];
        memcpy(&c.last_advert_timestamp, p + 67, 4);
        memcpy(c.out_path, p + 71, MAX_PATH_SIZE);
        if (!addContact(c)) {
            break; /* full */
        }
    }
}

/* ---- channels ------------------------------------------------------------ */

bool Node::channelUsed(uint8_t slot)
{
    ChannelDetails d;
    return slot < MC_MESH_CHANNELS && getChannel(slot, d) && d.name[0];
}

mc_err_t Node::channelAdd(const char *name, const char *psk_b64, uint8_t *slot)
{
    size_t nlen = name ? strlen(name) : 0;
    if (nlen == 0 || nlen >= sizeof(ChannelDetails::name)) {
        return MC_ERR_INVALID_ARG;
    }
    ChannelDetails d = {};
    memcpy(d.name, name, nlen);
    if (psk_b64 && psk_b64[0]) {
        int n = b64_decode(psk_b64, d.channel.secret, sizeof(d.channel.secret));
        if (n != 16 && n != 32) {
            return MC_ERR_INVALID_ARG;
        }
    } else if (name[0] == '#') {
        mesh::Utils::sha256(d.channel.secret, 16, (const uint8_t *)name, (int)nlen); /* hashtag channel */
    } else {
        mc_random(d.channel.secret, 16);
    }
    int free_slot = -1;
    for (uint8_t i = 0; i < MC_MESH_CHANNELS; i++) {
        ChannelDetails e;
        if (!channelUsed(i)) {
            if (free_slot < 0 && i > 0) {
                free_slot = i;
            }
        } else if (getChannel(i, e) && memcmp(e.channel.secret, d.channel.secret, sizeof(e.channel.secret)) == 0) {
            if (slot) {
                *slot = i; /* the same key: the channel is already there */
            }
            return MC_OK;
        }
    }
    if (free_slot < 0) {
        return MC_ERR_FULL;
    }
    setChannel(free_slot, d);
    if (slot) {
        *slot = (uint8_t)free_slot;
    }
    return MC_OK;
}

bool Node::channel(uint8_t slot, mc_mesh_channel_t *out)
{
    ChannelDetails d;
    if (!channelUsed(slot) || !getChannel(slot, d)) {
        return false;
    }
    static const uint8_t zero[16] = {};
    size_t klen = memcmp(d.channel.secret + 16, zero, 16) == 0 ? 16 : 32;
    snprintf(out->name, sizeof(out->name), "%s", d.name);
    b64_encode(d.channel.secret, klen, out->psk);
    return true;
}

mc_err_t Node::channelRemove(uint8_t slot)
{
    if (slot == 0) {
        return MC_ERR_INVALID_ARG; /* the public channel stays */
    }
    if (!channelUsed(slot)) {
        return MC_ERR_NOT_FOUND;
    }
    ChannelDetails none = {};
    setChannel(slot, none);
    for (size_t i = 0; i < _log_count; i++) {
        if (_log[i].channel == slot) {
            _log[i].channel = MC_MESH_GONE;
        }
    }
    return MC_OK;
}

size_t Node::saveChannels(uint8_t *out, size_t size)
{
    size_t n = 0;
    for (uint8_t i = 1; i < MC_MESH_CHANNELS && n + CHANNEL_RECORD <= size; i++) {
        ChannelDetails d;
        if (!channelUsed(i) || !getChannel(i, d)) {
            continue;
        }
        out[n] = i;
        memcpy(out + n + 1, d.name, 32);
        memcpy(out + n + 33, d.channel.secret, 32);
        n += CHANNEL_RECORD;
    }
    return n;
}

void Node::loadChannels(const uint8_t *data, size_t len)
{
    for (size_t o = 0; o + CHANNEL_RECORD <= len; o += CHANNEL_RECORD) {
        uint8_t slot = data[o];
        if (slot == 0 || slot >= MC_MESH_CHANNELS) {
            continue;
        }
        ChannelDetails d = {};
        memcpy(d.name, data + o + 1, 32);
        d.name[31] = '\0';
        memcpy(d.channel.secret, data + o + 33, 32);
        setChannel(slot, d);
    }
}

/* ---- messages ------------------------------------------------------------ */

mc_mesh_message_t *Node::logNew()
{
    mc_mesh_message_t *m = &_log[_log_head];
    _log_head = (_log_head + 1) % MC_MESH_LOG_MAX;
    if (_log_count < MC_MESH_LOG_MAX) {
        _log_count++;
    }
    memset(m, 0, sizeof(*m));
    m->seq = ++_seq;
    return m;
}

void Node::logChanged(const mc_mesh_message_t *m)
{
    if (hooks.message) {
        hooks.message(hooks.ctx, m);
    }
}

mc_mesh_message_t *Node::findSeq(uint32_t seq)
{
    for (size_t i = 0; i < _log_count; i++) {
        if (_log[i].seq == seq) {
            return &_log[i];
        }
    }
    return nullptr;
}

bool Node::message(size_t index, mc_mesh_message_t *out) const
{
    if (index >= _log_count) {
        return false;
    }
    size_t slot = (_log_head + MC_MESH_LOG_MAX - 1 - index) % MC_MESH_LOG_MAX;
    *out = _log[slot];
    return true;
}

static void copy_text(char *dst, size_t size, const char *src)
{
    snprintf(dst, size, "%s", src ? src : "");
}

mc_err_t Node::send(const uint8_t key[MC_MESH_KEY_LEN], const char *text)
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return MC_ERR_NOT_FOUND;
    }
    uint32_t ts = getRTCClock()->getCurrentTimeUnique();
    uint32_t ack = 0, timeout = 0;
    int r = sendMessage(*c, ts, 0, text, ack, timeout);
    if (r == MSG_SEND_FAILED) {
        return MC_ERR_IO;
    }
    mc_mesh_message_t *m = logNew();
    m->time = ts;
    memcpy(m->key, key, MC_MESH_KEY_LEN);
    copy_text(m->peer, sizeof(m->peer), c->name);
    copy_text(m->text, sizeof(m->text), text);
    m->channel = MC_MESH_DIRECT;
    m->state = MC_MESH_MSG_SENT;
    Pending *slot = &_pending[0];
    for (Pending &p : _pending) {
        if (!p.ack) {
            slot = &p;
            break;
        }
    }
    *slot = {ack, m->seq, hooks.now_ms(hooks.ctx) + timeout};
    logChanged(m);
    return MC_OK;
}

mc_err_t Node::sendChannel(uint8_t slot, const char *text)
{
    ChannelDetails d;
    if (!channelUsed(slot) || !getChannel(slot, d)) {
        return MC_ERR_NOT_FOUND;
    }
    uint32_t ts = getRTCClock()->getCurrentTimeUnique();
    if (!sendGroupMessage(ts, d.channel, _name, text, (int)strlen(text))) {
        return MC_ERR_IO;
    }
    mc_mesh_message_t *m = logNew();
    m->time = ts;
    m->channel = slot;
    copy_text(m->peer, sizeof(m->peer), _name);
    copy_text(m->text, sizeof(m->text), text);
    m->state = MC_MESH_MSG_SENT; /* the channel has no confirmation */
    logChanged(m);
    return MC_OK;
}

ContactInfo *Node::processAck(const uint8_t *data)
{
    uint32_t ack;
    memcpy(&ack, data, 4);
    for (Pending &p : _pending) {
        if (p.ack && p.ack == ack) {
            mc_mesh_message_t *m = findSeq(p.seq);
            p.ack = 0;
            if (m && m->state != MC_MESH_MSG_DELIVERED) {
                m->state = MC_MESH_MSG_DELIVERED;
                logChanged(m);
                return lookupContactByPubKey(m->key, MC_MESH_KEY_LEN);
            }
        }
    }
    return nullptr;
}

void Node::onDiscoveredContact(ContactInfo &, bool, uint8_t, const uint8_t *)
{
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
}

void Node::onContactPathUpdated(const ContactInfo &)
{
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
}

void Node::onMessageRecv(const ContactInfo &from, mesh::Packet *, uint32_t sender_timestamp, const char *text)
{
    mc_mesh_message_t *m = logNew();
    m->time = sender_timestamp;
    memcpy(m->key, from.id.pub_key, MC_MESH_KEY_LEN);
    copy_text(m->peer, sizeof(m->peer), from.name);
    copy_text(m->text, sizeof(m->text), text);
    m->channel = MC_MESH_DIRECT;
    m->state = MC_MESH_MSG_IN;
    logChanged(m);
}

void Node::onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                               const uint8_t *, const char *text)
{
    onMessageRecv(from, pkt, sender_timestamp, text);
}

void Node::onChannelMessageRecv(const mesh::GroupChannel &ch, mesh::Packet *, uint32_t timestamp, const char *text)
{
    int slot = findChannelIdx(ch);
    if (slot < 0) {
        return;
    }
    /* Channel messages read "<sender>: <text>". */
    mc_mesh_message_t *m = logNew();
    m->time = timestamp;
    m->channel = (uint8_t)slot;
    const char *sep = strstr(text, ": ");
    if (sep && (size_t)(sep - text) < sizeof(m->peer)) {
        memcpy(m->peer, text, (size_t)(sep - text));
        m->peer[sep - text] = '\0';
        copy_text(m->text, sizeof(m->text), sep + 2);
    } else {
        copy_text(m->text, sizeof(m->text), text);
    }
    m->state = MC_MESH_MSG_IN;
    logChanged(m);
}

} // namespace mosscode
