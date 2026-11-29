#include <stdio.h>
#include <string.h>

#include "mesh_node.h"

namespace mosscode {

/* The public channel every MeshCore device knows. */
static const char PUBLIC_NAME[] = "Public";
static const char PUBLIC_PSK[] = "izOH6cXN6mrJ5e26oRXNcg==";

/* Contacts as stored: pub key, name, type, flags, path length, advert time,
 * path, then (since 0.21) last heard and position. */
static const size_t CONTACT_RECORD_V1 = 32 + 32 + 1 + 1 + 1 + 4 + MAX_PATH_SIZE;
static const size_t CONTACT_RECORD = CONTACT_RECORD_V1 + 4 + 4 + 4;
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

/* ---- repeats of own packets ---------------------------------------------- */

bool CountingTables::wasSeen(const mesh::Packet *packet)
{
    bool seen = SimpleMeshTables::wasSeen(packet);
    if (seen) {
        uint8_t h[MAX_HASH_SIZE];
        packet->calculatePacketHash(h);
        for (Watch &w : _watch) {
            if (w.seq && memcmp(w.hash, h, sizeof(h)) == 0 && w.count < 255) {
                w.count++;
                w.fresh = true;
            }
        }
    }
    return seen;
}

void CountingTables::watch(const mesh::Packet *packet, uint32_t seq)
{
    Watch &w = _watch[_next];
    _next = (_next + 1) % WATCH;
    packet->calculatePacketHash(w.hash);
    w.seq = seq;
    w.count = 0;
    w.fresh = false;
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

void Node::resetState()
{
    self_id = mesh::LocalIdentity(&rng);
    resetContacts();
    for (uint8_t slot = 1; slot < MC_MESH_CHANNELS; slot++) {
        channelRemove(slot); /* free slots just say so */
    }
    _log_count = 0;
    _log_dirty = false;
    memset(_pending, 0, sizeof(_pending));
    _blocked_count = 0;
    _name[0] = '\0';
    _probe = {};
    _probe_tag = 0;
}

void Node::selfPub(uint8_t out[32]) const
{
    memcpy(out, self_id.pub_key, 32);
}

/* An advert of this node, with the position if it is shared. */
mesh::Packet *Node::selfAdvert()
{
    if (_share_pos && (_lat || _lon)) {
        return createSelfAdvert(_name, _lat / 1e6, _lon / 1e6);
    }
    return createSelfAdvert(_name);
}

void Node::setPosition(int32_t lat_e6, int32_t lon_e6, bool share)
{
    _lat = lat_e6;
    _lon = lon_e6;
    _share_pos = share;
}

bool Node::advert()
{
    mesh::Packet *pkt = selfAdvert();
    if (!pkt) {
        return false;
    }
    sendFlood(pkt);
    return true;
}

bool Node::advertLocal()
{
    mesh::Packet *pkt = selfAdvert();
    if (!pkt) {
        return false;
    }
    sendZeroHop(pkt);
    return true;
}

void Node::loop()
{
    BaseChatMesh::loop();
    if (_probe.state == MC_MESH_PROBE_WAITING && (int32_t)(hooks.now_ms(hooks.ctx) - _probe_deadline) > 0) {
        _probe.state = MC_MESH_PROBE_NO_ANSWER;
        _probe_tag = 0;
    }
    tables.drain([this](uint32_t seq, uint8_t count) {
        mc_mesh_message_t *m = findSeq(seq);
        if (m && m->repeats != count) {
            m->repeats = count;
            logChanged(m);
        }
    });
    uint32_t now = hooks.now_ms(hooks.ctx);
    for (Pending &p : _pending) {
        if (!p.ack || (int32_t)(now - p.deadline) <= 0) {
            continue;
        }
        uint32_t seq = p.seq;
        p.ack = 0;
        mc_mesh_message_t *m = findSeq(seq);
        if (!m || m->state != MC_MESH_MSG_SENT) {
            continue;
        }
        bool newer = false; /* a later attempt is still waiting */
        for (const Pending &q : _pending) {
            newer |= q.ack && q.seq == seq;
        }
        if (newer) {
            continue;
        }
        if (m->attempt >= MC_MESH_ATTEMPTS || sendAttempt(m) != MC_OK) {
            m->state = MC_MESH_MSG_FAILED;
        }
        logChanged(m);
    }
}

/* ---- contacts ------------------------------------------------------------ */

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

bool Node::contactInfo(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_contact_info_t *out)
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return false;
    }
    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", c->name);
    memcpy(out->pub, c->id.pub_key, sizeof(out->pub));
    out->type = c->type;
    out->flags = c->flags;
    if (c->out_path_len == OUT_PATH_UNKNOWN) {
        out->path_len = 0xFF;
        out->hash_size = 1;
    } else {
        out->path_len = c->out_path_len & 63;
        out->hash_size = (uint8_t)((c->out_path_len >> 6) + 1);
        size_t bytes = (size_t)out->path_len * out->hash_size;
        memcpy(out->path, c->out_path, bytes < sizeof(out->path) ? bytes : sizeof(out->path));
    }
    out->lat_e6 = c->gps_lat;
    out->lon_e6 = c->gps_lon;
    out->advert_time = c->last_advert_timestamp;
    out->heard = c->lastmod;
    return true;
}

bool Node::setContactFlags(const uint8_t key[MC_MESH_KEY_LEN], uint8_t flags)
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return false;
    }
    const uint8_t mine = MC_MESH_CF_FAVOURITE | MC_MESH_CF_MUTED;
    c->flags = (uint8_t)((c->flags & ~mine) | (flags & mine));
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
    return true;
}

uint8_t Node::contactFlags(const uint8_t key[MC_MESH_KEY_LEN])
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    return c ? c->flags : 0;
}

bool Node::resetPath(const uint8_t key[MC_MESH_KEY_LEN])
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return false;
    }
    resetPathTo(*c);
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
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
        memcpy(p + CONTACT_RECORD_V1, &c.lastmod, 4);
        memcpy(p + CONTACT_RECORD_V1 + 4, &c.gps_lat, 4);
        memcpy(p + CONTACT_RECORD_V1 + 8, &c.gps_lon, 4);
        n += CONTACT_RECORD;
    }
    return n;
}

void Node::loadContacts(const uint8_t *data, size_t len)
{
    /* records of 0.18 .. 0.20 have no last-heard time and position */
    size_t rec = len % CONTACT_RECORD == 0 ? CONTACT_RECORD : len % CONTACT_RECORD_V1 == 0 ? CONTACT_RECORD_V1 : 0;
    for (size_t o = 0; rec && o + rec <= len; o += rec) {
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
        if (rec == CONTACT_RECORD) {
            memcpy(&c.lastmod, p + CONTACT_RECORD_V1, 4);
            memcpy(&c.gps_lat, p + CONTACT_RECORD_V1 + 4, 4);
            memcpy(&c.gps_lon, p + CONTACT_RECORD_V1 + 8, 4);
        }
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
            _log_dirty = true;
        }
    }
    return MC_OK;
}

mc_err_t Node::channelRename(uint8_t slot, const char *name)
{
    size_t nlen = name ? strlen(name) : 0;
    ChannelDetails d;
    if (nlen == 0 || nlen >= sizeof(d.name)) {
        return MC_ERR_INVALID_ARG;
    }
    if (!channelUsed(slot) || !getChannel(slot, d)) {
        return MC_ERR_NOT_FOUND;
    }
    memset(d.name, 0, sizeof(d.name));
    memcpy(d.name, name, nlen);
    setChannel(slot, d);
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

void Node::setBlocked(const char (*names)[MC_MESH_NAME_MAX], size_t count)
{
    _blocked_count = count < MC_MESH_BLOCKED_MAX ? count : MC_MESH_BLOCKED_MAX;
    for (size_t i = 0; i < _blocked_count; i++) {
        snprintf(_blocked[i], sizeof(_blocked[i]), "%s", names[i]);
    }
}

bool Node::isBlocked(const char *name) const
{
    for (size_t i = 0; i < _blocked_count; i++) {
        if (strcmp(_blocked[i], name) == 0) {
            return true;
        }
    }
    return false;
}

/* MeshCore apps mention with "@[name]". */
bool Node::mentionsMe(const char *text) const
{
    char tag[MC_MESH_NAME_MAX + 4];
    snprintf(tag, sizeof(tag), "@[%s]", _name);
    return strstr(text, tag) != nullptr;
}

/* ---- message log ----------------------------------------------------------- */

mc_mesh_message_t *Node::logNew()
{
    if (_log_count == MC_MESH_LOG_MAX) { /* drop the oldest */
        memmove(_log, _log + 1, sizeof(_log[0]) * (MC_MESH_LOG_MAX - 1));
        _log_count--;
    }
    mc_mesh_message_t *m = &_log[_log_count++];
    memset(m, 0, sizeof(*m));
    m->seq = ++_seq;
    m->hops = 0xFF;
    _log_dirty = true;
    return m;
}

void Node::logChanged(const mc_mesh_message_t *m)
{
    _log_dirty = true;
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
    *out = _log[_log_count - 1 - index];
    return true;
}

bool Node::inChat(const mc_mesh_message_t &m, uint8_t channel, const uint8_t *key) const
{
    if (channel != MC_MESH_DIRECT) {
        return m.channel == channel;
    }
    return m.channel == MC_MESH_DIRECT && key && memcmp(m.key, key, MC_MESH_KEY_LEN) == 0;
}

void Node::markRead(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN])
{
    for (size_t i = 0; i < _log_count; i++) {
        if ((_log[i].flags & MC_MESH_MSGF_UNREAD) && inChat(_log[i], channel, key)) {
            _log[i].flags &= (uint8_t)~MC_MESH_MSGF_UNREAD;
            _log_dirty = true;
        }
    }
}

bool Node::deleteMessage(uint32_t seq)
{
    for (size_t i = 0; i < _log_count; i++) {
        if (_log[i].seq == seq) {
            memmove(_log + i, _log + i + 1, sizeof(_log[0]) * (_log_count - i - 1));
            _log_count--;
            _log_dirty = true;
            return true;
        }
    }
    return false;
}

size_t Node::clearChat(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN])
{
    size_t kept = 0, removed = 0;
    for (size_t i = 0; i < _log_count; i++) {
        if (inChat(_log[i], channel, key)) {
            removed++;
        } else {
            _log[kept++] = _log[i];
        }
    }
    _log_count = kept;
    _log_dirty |= removed > 0;
    return removed;
}

size_t Node::pruneChannel(uint8_t slot, uint32_t before)
{
    const uint32_t clock_set = 1735689600u; /* 2025: older times come from senders without a clock */
    size_t kept = 0, removed = 0;
    for (size_t i = 0; i < _log_count; i++) {
        if (_log[i].channel == slot && _log[i].time >= clock_set && _log[i].time < before) {
            removed++;
        } else {
            _log[kept++] = _log[i];
        }
    }
    _log_count = kept;
    _log_dirty |= removed > 0;
    return removed;
}

/* Header: "MCL", version, record size (2), count (2). */
size_t Node::saveLog(uint8_t *out, size_t size) const
{
    size_t need = 8 + sizeof(_log[0]) * _log_count;
    if (size < need) {
        return 0;
    }
    uint16_t rec = sizeof(_log[0]), count = (uint16_t)_log_count;
    memcpy(out, "MCL1", 4);
    memcpy(out + 4, &rec, 2);
    memcpy(out + 6, &count, 2);
    memcpy(out + 8, _log, sizeof(_log[0]) * _log_count);
    return need;
}

bool Node::loadLog(const uint8_t *data, size_t len)
{
    uint16_t rec = 0, count = 0;
    if (len < 8 || memcmp(data, "MCL1", 4) != 0) {
        return false;
    }
    memcpy(&rec, data + 4, 2);
    memcpy(&count, data + 6, 2);
    if (rec != sizeof(_log[0]) || count > MC_MESH_LOG_MAX || len < 8 + (size_t)rec * count) {
        return false;
    }
    memcpy(_log, data + 8, (size_t)rec * count);
    _log_count = count;
    for (size_t i = 0; i < _log_count; i++) {
        _log[i].text[MC_MESH_TEXT_MAX] = '\0';
        _log[i].peer[MC_MESH_NAME_MAX - 1] = '\0';
        if (_log[i].seq > _seq) {
            _seq = _log[i].seq;
        }
        if (_log[i].state == MC_MESH_MSG_SENT) {
            _log[i].state = MC_MESH_MSG_FAILED; /* nobody waits for its ack any more */
        }
    }
    return true;
}

/* ---- sending ------------------------------------------------------------- */

static void copy_text(char *dst, size_t size, const char *src)
{
    snprintf(dst, size, "%s", src ? src : "");
}

void Node::trackAck(uint32_t ack, uint32_t seq, uint32_t timeout)
{
    Pending *slot = &_pending[0];
    uint32_t oldest = 0;
    uint32_t now = hooks.now_ms(hooks.ctx);
    for (Pending &p : _pending) {
        if (!p.ack) {
            slot = &p;
            break;
        }
        if (now - p.deadline > oldest) { /* all busy: the one waiting longest */
            oldest = now - p.deadline;
            slot = &p;
        }
    }
    *slot = {ack, seq, now + timeout};
}

/* One send of a direct message; the last attempt goes by flood. */
mc_err_t Node::sendAttempt(mc_mesh_message_t *m)
{
    ContactInfo *c = lookupContactByPubKey(m->key, MC_MESH_KEY_LEN);
    if (!c) {
        return MC_ERR_NOT_FOUND;
    }
    if (m->attempt + 1 >= MC_MESH_ATTEMPTS && c->out_path_len != OUT_PATH_UNKNOWN) {
        resetPathTo(*c);
    }
    uint32_t ack = 0, timeout = 0;
    if (sendMessage(*c, m->time, m->attempt, m->text, ack, timeout) == MSG_SEND_FAILED) {
        return MC_ERR_IO;
    }
    m->attempt++;
    m->state = MC_MESH_MSG_SENT;
    trackAck(ack, m->seq, timeout);
    return MC_OK;
}

mc_err_t Node::send(const uint8_t key[MC_MESH_KEY_LEN], const char *text)
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return MC_ERR_NOT_FOUND;
    }
    mc_mesh_message_t *m = logNew();
    m->time = getRTCClock()->getCurrentTimeUnique();
    memcpy(m->key, key, MC_MESH_KEY_LEN);
    copy_text(m->peer, sizeof(m->peer), c->name);
    copy_text(m->text, sizeof(m->text), text);
    m->channel = MC_MESH_DIRECT;
    if (sendAttempt(m) != MC_OK) {
        _log_count--; /* not sent: not logged */
        return MC_ERR_IO;
    }
    logChanged(m);
    return MC_OK;
}

void Node::sendFloodScoped(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint32_t delay_millis)
{
    if (_pending_channel_seq) {
        tables.watch(pkt, _pending_channel_seq);
    }
    BaseChatMesh::sendFloodScoped(channel, pkt, delay_millis);
}

mc_err_t Node::sendChannel(uint8_t slot, const char *text)
{
    ChannelDetails d;
    if (!channelUsed(slot) || !getChannel(slot, d)) {
        return MC_ERR_NOT_FOUND;
    }
    uint32_t ts = getRTCClock()->getCurrentTimeUnique();
    mc_mesh_message_t *m = logNew();
    _pending_channel_seq = m->seq;
    bool ok = sendGroupMessage(ts, d.channel, _name, text, (int)strlen(text));
    _pending_channel_seq = 0;
    if (!ok) {
        _log_count--;
        return MC_ERR_IO;
    }
    m->time = ts;
    m->channel = slot;
    copy_text(m->peer, sizeof(m->peer), _name);
    copy_text(m->text, sizeof(m->text), text);
    m->state = MC_MESH_MSG_SENT; /* the channel has no confirmation */
    logChanged(m);
    return MC_OK;
}

mc_err_t Node::resend(uint32_t seq)
{
    mc_mesh_message_t *m = findSeq(seq);
    if (!m) {
        return MC_ERR_NOT_FOUND;
    }
    if (m->state == MC_MESH_MSG_IN || m->channel == MC_MESH_GONE) {
        return MC_ERR_INVALID_ARG;
    }
    if (m->channel != MC_MESH_DIRECT) {
        /* the same packet again: who has it drops it, who missed it gets it */
        ChannelDetails d;
        if (!channelUsed(m->channel) || !getChannel(m->channel, d)) {
            return MC_ERR_NOT_FOUND;
        }
        _pending_channel_seq = m->seq;
        bool ok = sendGroupMessage(m->time, d.channel, _name, m->text, (int)strlen(m->text));
        _pending_channel_seq = 0;
        return ok ? MC_OK : MC_ERR_IO;
    }
    if (m->state == MC_MESH_MSG_FAILED) {
        m->attempt = MC_MESH_ATTEMPTS - 1; /* a failed one: straight to flood */
    }
    mc_err_t err = sendAttempt(m);
    if (err == MC_OK) {
        logChanged(m);
    }
    return err;
}

ContactInfo *Node::processAck(const uint8_t *data)
{
    uint32_t ack;
    memcpy(&ack, data, 4);
    for (Pending &p : _pending) {
        if (!p.ack || p.ack != ack) {
            continue;
        }
        uint32_t seq = p.seq;
        for (Pending &q : _pending) { /* earlier attempts are answered too */
            if (q.seq == seq) {
                q.ack = 0;
            }
        }
        mc_mesh_message_t *m = findSeq(seq);
        if (m && m->state != MC_MESH_MSG_DELIVERED) {
            m->state = MC_MESH_MSG_DELIVERED;
            logChanged(m);
            return lookupContactByPubKey(m->key, MC_MESH_KEY_LEN);
        }
    }
    return nullptr;
}

/* ---- contacts by key, paths, ping and trace -------------------------------- */

mc_err_t Node::addContactKey(const uint8_t pub[32], const char *name, uint8_t type)
{
    size_t n = name ? strlen(name) : 0;
    if (n == 0 || n >= sizeof(ContactInfo::name) || type < 1 || type > 4) {
        return MC_ERR_INVALID_ARG;
    }
    if (memcmp(pub, self_id.pub_key, PUB_KEY_SIZE) == 0) {
        return MC_ERR_INVALID_ARG; /* that is this node */
    }
    ContactInfo *c = lookupContactByPubKey(pub, PUB_KEY_SIZE);
    if (!c) {
        ContactInfo nc = {};
        nc.id = mesh::Identity(pub);
        nc.type = type; /* type 0 would land in an anonymous slot */
        nc.out_path_len = OUT_PATH_UNKNOWN;
        nc.lastmod = getRTCClock()->getCurrentTime();
        if (!addContact(nc)) {
            return MC_ERR_FULL;
        }
        c = lookupContactByPubKey(pub, PUB_KEY_SIZE);
        if (!c) {
            return MC_ERR_FULL;
        }
    }
    memset(c->name, 0, sizeof(c->name));
    memcpy(c->name, name, n);
    c->type = type;
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
    return MC_OK;
}

bool Node::setPath(const uint8_t key[MC_MESH_KEY_LEN], const uint8_t *hashes, uint8_t n)
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c || n > 63 || n > MAX_PATH_SIZE) {
        return false;
    }
    memcpy(c->out_path, hashes, n);
    c->out_path_len = n; /* one byte per hop */
    c->lastmod = getRTCClock()->getCurrentTime();
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
    return true;
}

static const uint8_t REQ_TELEMETRY = 0x03;  /* REQ_TYPE_GET_TELEMETRY_DATA */
static const uint8_t PERM_BASE = 0x01;      /* TELEM_PERM_BASE: battery */

mc_err_t Node::ping(const uint8_t key[MC_MESH_KEY_LEN])
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return MC_ERR_NOT_FOUND;
    }
    /* as the MeshCore app: a base telemetry request by flood finds the path */
    uint8_t req[9] = {REQ_TELEMETRY, (uint8_t)~PERM_BASE, 0, 0, 0};
    getRNG()->random(&req[5], 4); /* makes the packet unique */
    uint8_t keep = c->out_path_len;
    c->out_path_len = OUT_PATH_UNKNOWN;
    uint32_t tag = 0, timeout = 0;
    int r = sendRequest(*c, req, sizeof(req), tag, timeout);
    c->out_path_len = keep;
    if (r == MSG_SEND_FAILED) {
        return MC_ERR_IO;
    }
    uint32_t now = hooks.now_ms(hooks.ctx);
    _probe = {};
    _probe.kind = MC_MESH_PROBE_PING;
    _probe.state = MC_MESH_PROBE_WAITING;
    memcpy(_probe.key, key, MC_MESH_KEY_LEN);
    _probe_tag = tag;
    _probe_start = now;
    _probe_deadline = now + 2 * timeout + 3000; /* there and back */
    return MC_OK;
}

mc_err_t Node::trace(const uint8_t key[MC_MESH_KEY_LEN])
{
    ContactInfo *c = lookupContactByPubKey(key, MC_MESH_KEY_LEN);
    if (!c) {
        return MC_ERR_NOT_FOUND;
    }
    if (c->out_path_len == OUT_PATH_UNKNOWN || (c->out_path_len >> 6) != 0) {
        return MC_ERR_INVALID_STATE; /* no path, or not of one-byte hashes */
    }
    /* the repeaters on the way (and the contact if it repeats), then back */
    uint8_t there[MC_MESH_PROBE_HOPS], n = c->out_path_len & 63;
    if (n > MC_MESH_PROBE_HOPS / 2) {
        return MC_ERR_INVALID_STATE;
    }
    memcpy(there, c->out_path, n);
    if (c->type == ADV_TYPE_REPEATER || c->type == ADV_TYPE_ROOM) {
        there[n++] = c->id.pub_key[0];
    }
    if (n == 0) {
        return MC_ERR_INVALID_STATE; /* a direct neighbour that does not repeat */
    }
    uint8_t path[MC_MESH_PROBE_HOPS];
    uint8_t len = 0;
    for (uint8_t i = 0; i < n; i++) {
        path[len++] = there[i];
    }
    for (int i = (int)n - 2; i >= 0; i--) {
        path[len++] = there[i];
    }
    uint32_t tag = 0;
    getRNG()->random((uint8_t *)&tag, sizeof(tag));
    mesh::Packet *pkt = createTrace(tag, 0, 0);
    if (!pkt) {
        return MC_ERR_NO_MEM;
    }
    sendDirect(pkt, path, len);
    uint32_t now = hooks.now_ms(hooks.ctx);
    uint32_t air = _radio->getEstAirtimeFor(pkt->payload_len + len + 2);
    _probe = {};
    _probe.kind = MC_MESH_PROBE_TRACE;
    _probe.state = MC_MESH_PROBE_WAITING;
    memcpy(_probe.key, key, MC_MESH_KEY_LEN);
    _probe.n = len;
    memcpy(_probe.hash, path, len);
    _probe_tag = tag;
    _probe_start = now;
    _probe_deadline = now + calcDirectTimeoutMillisFor(air, len) + 3000;
    return MC_OK;
}

/* A ping from someone: answer with the battery voltage (Cayenne LPP), as
 * MeshCore nodes do; the answer travels with the path back. */
uint8_t Node::onContactRequest(const ContactInfo &, uint32_t sender_timestamp, const uint8_t *data, uint8_t len,
                               uint8_t *reply)
{
    if (len < 2 || data[0] != REQ_TELEMETRY || !(PERM_BASE & (uint8_t)~data[1])) {
        return 0;
    }
    uint16_t cv = hooks.battery_mv ? (uint16_t)(hooks.battery_mv(hooks.ctx) / 10) : 0; /* 0.01 V */
    memcpy(reply, &sender_timestamp, 4); /* the tag */
    reply[4] = 1;   /* channel: this node */
    reply[5] = 116; /* LPP voltage */
    reply[6] = (uint8_t)(cv >> 8);
    reply[7] = (uint8_t)cv;
    return 8;
}

bool Node::onContactPathRecv(ContactInfo &from, uint8_t *in_path, uint8_t in_path_len, uint8_t *out_path,
                             uint8_t out_path_len, uint8_t extra_type, uint8_t *extra, uint8_t extra_len)
{
    uint32_t tag = 0;
    if (extra_type == PAYLOAD_TYPE_RESPONSE && extra_len > 4) {
        memcpy(&tag, extra, 4);
    }
    if (!_probe_tag || tag != _probe_tag || _probe.kind != MC_MESH_PROBE_PING) {
        return BaseChatMesh::onContactPathRecv(from, in_path, in_path_len, out_path, out_path_len, extra_type, extra,
                                               extra_len);
    }
    /* the answer to our ping: keep the path it found, no reciprocal path */
    from.out_path_len = mesh::Packet::copyPath(from.out_path, out_path, out_path_len);
    from.lastmod = getRTCClock()->getCurrentTime();
    onContactPathUpdated(from);
    _probe.state = MC_MESH_PROBE_DONE;
    _probe.rtt_ms = hooks.now_ms(hooks.ctx) - _probe_start;
    _probe.out_hops = out_path_len & 63;
    _probe.back_hops = in_path_len & 63;
    _probe.n = (uint8_t)((out_path_len >> 6) == 0 && _probe.out_hops <= MC_MESH_PROBE_HOPS ? _probe.out_hops : 0);
    memcpy(_probe.hash, out_path, _probe.n);
    for (uint8_t i = 4; i + 3 < extra_len; i++) { /* the voltage in the LPP data */
        if (extra[i] == 1 && extra[i + 1] == 116) {
            _probe.battery_mv = (uint16_t)(((extra[i + 2] << 8) | extra[i + 3]) * 10);
            break;
        }
    }
    _probe_tag = 0;
    return false;
}

void Node::onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t, uint8_t flags, const uint8_t *path_snrs,
                       const uint8_t *, uint8_t path_len)
{
    if (!_probe_tag || tag != _probe_tag || _probe.kind != MC_MESH_PROBE_TRACE || (flags & 3) != 0) {
        return;
    }
    uint8_t n = path_len < MC_MESH_PROBE_HOPS ? path_len : MC_MESH_PROBE_HOPS;
    for (uint8_t i = 0; i < n; i++) {
        _probe.snr_x4[i] = (int8_t)path_snrs[i];
    }
    _probe.snr_x4[n] = packet->_snr;
    _probe.n = n;
    _probe.state = MC_MESH_PROBE_DONE;
    _probe.rtt_ms = hooks.now_ms(hooks.ctx) - _probe_start;
    _probe_tag = 0;
}

/* ---- receiving ----------------------------------------------------------- */

/* MeshCore reports a newly stored contact with is_new = false; compare before and after. */
void Node::onAdvertRecv(mesh::Packet *packet, const mesh::Identity &id, uint32_t timestamp, const uint8_t *app_data,
                        size_t app_data_len)
{
    bool known = lookupContactByPubKey(id.pub_key, PUB_KEY_SIZE) != nullptr;
    BaseChatMesh::onAdvertRecv(packet, id, timestamp, app_data, app_data_len);
    ContactInfo *c = known ? nullptr : lookupContactByPubKey(id.pub_key, PUB_KEY_SIZE);
    if (c && hooks.new_contact) {
        hooks.new_contact(hooks.ctx, c->name);
    }
}

void Node::onDiscoveredContact(ContactInfo &, bool, uint8_t, const uint8_t *)
{
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
}

void Node::onContactsFull()
{
    if (hooks.contacts_full) {
        hooks.contacts_full(hooks.ctx);
    }
}

void Node::onContactPathUpdated(const ContactInfo &)
{
    if (hooks.contacts_changed) {
        hooks.contacts_changed(hooks.ctx);
    }
}

static uint8_t hops_of(const mesh::Packet *pkt, uint8_t known_path)
{
    if (!pkt) {
        return 0xFF;
    }
    if (pkt->isRouteFlood()) {
        return pkt->getPathHashCount();
    }
    return known_path == OUT_PATH_UNKNOWN ? 0xFF : (uint8_t)(known_path & 63);
}

void Node::onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp, const char *text)
{
    mc_mesh_message_t *m = logNew();
    m->time = sender_timestamp;
    memcpy(m->key, from.id.pub_key, MC_MESH_KEY_LEN);
    copy_text(m->peer, sizeof(m->peer), from.name);
    copy_text(m->text, sizeof(m->text), text);
    m->channel = MC_MESH_DIRECT;
    m->state = MC_MESH_MSG_IN;
    m->hops = hops_of(pkt, from.out_path_len);
    m->snr_x4 = pkt ? pkt->_snr : 0;
    m->flags = MC_MESH_MSGF_UNREAD;
    logChanged(m);
}

void Node::onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                               const uint8_t *, const char *text)
{
    onMessageRecv(from, pkt, sender_timestamp, text);
}

void Node::onChannelMessageRecv(const mesh::GroupChannel &ch, mesh::Packet *pkt, uint32_t timestamp, const char *text)
{
    int slot = findChannelIdx(ch);
    if (slot < 0) {
        return;
    }
    /* Channel messages read "<sender>: <text>". */
    char peer[MC_MESH_NAME_MAX] = "";
    const char *body = text;
    const char *sep = strstr(text, ": ");
    if (sep && (size_t)(sep - text) < sizeof(peer)) {
        memcpy(peer, text, (size_t)(sep - text));
        peer[sep - text] = '\0';
        body = sep + 2;
    }
    if (peer[0] && isBlocked(peer)) {
        return;
    }
    mc_mesh_message_t *m = logNew();
    m->time = timestamp;
    m->channel = (uint8_t)slot;
    copy_text(m->peer, sizeof(m->peer), peer);
    copy_text(m->text, sizeof(m->text), body);
    m->state = MC_MESH_MSG_IN;
    m->hops = hops_of(pkt, OUT_PATH_UNKNOWN);
    m->snr_x4 = pkt ? pkt->_snr : 0;
    m->flags = (uint8_t)(MC_MESH_MSGF_UNREAD | (mentionsMe(body) ? MC_MESH_MSGF_MENTION : 0));
    logChanged(m);
}

} // namespace mosscode
