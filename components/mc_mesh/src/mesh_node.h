/*
 * One MeshCore node: the BaseChatMesh of MeshCore on a radio port, with the
 * message log, delivery tracking and retries. The OS runs one (mc_mesh.cpp);
 * tests run two on a loopback radio.
 */
#pragma once

#include <Mesh.h>
#include <helpers/BaseChatMesh.h>
#include <helpers/SimpleMeshTables.h>
#include <helpers/StaticPoolPacketManager.h>

#include "mc_mesh.h"

namespace mosscode {

/* How a node reaches its radio. */
struct RadioPort {
    void *ctx;
    int (*recv)(void *ctx, uint8_t *buf, int size, float *rssi, float *snr);
    bool (*send)(void *ctx, const uint8_t *data, int len);
    bool (*send_done)(void *ctx);
    bool (*receiving)(void *ctx);
    uint32_t (*airtime_ms)(void *ctx, int len);
    uint8_t (*sf)(void *ctx); /* current spreading factor (settings may change) */
};

/* What a node tells its owner. Called with the node busy: do not call back. */
struct NodeHooks {
    void *ctx;
    void (*contacts_changed)(void *ctx);
    void (*message)(void *ctx, const mc_mesh_message_t *msg);
    uint32_t (*now_ms)(void *ctx);
    uint32_t (*epoch)(void *ctx); /* 0 if the wall clock is unknown */
    void (*new_contact)(void *ctx, const char *name); /* optional */
    void (*contacts_full)(void *ctx);                 /* optional */
    uint16_t (*battery_mv)(void *ctx);                /* optional: for answers to a ping */
};

class PortRadio : public mesh::Radio {
public:
    explicit PortRadio(const RadioPort &port) : _port(port) {}
    int recvRaw(uint8_t *bytes, int sz) override;
    uint32_t getEstAirtimeFor(int len) override { return _port.airtime_ms(_port.ctx, len); }
    float packetScore(float snr, int len) override;
    bool startSendRaw(const uint8_t *bytes, int len) override;
    bool isSendComplete() override;
    void onSendFinished() override { _sending = false; }
    bool isInRecvMode() const override { return !_sending; }
    bool isReceiving() override { return _port.receiving && _port.receiving(_port.ctx); }
    float getLastRSSI() const override { return _rssi; }
    float getLastSNR() const override { return _snr; }

private:
    RadioPort _port;
    bool _sending = false;
    float _rssi = 0, _snr = 0;
};

class HookClock : public mesh::MillisecondClock {
public:
    explicit HookClock(const NodeHooks &h) : _h(h) {}
    unsigned long getMillis() override { return _h.now_ms(_h.ctx); }

private:
    NodeHooks _h;
};

class RandomSource : public mesh::RNG {
public:
    void random(uint8_t *dest, size_t sz) override { mc_random(dest, sz); }
};

/* Wall clock: the system time if it is set, else time learned from the mesh. */
class MeshTime : public mesh::RTCClock {
public:
    explicit MeshTime(const NodeHooks &h) : _h(h) {}
    uint32_t getCurrentTime() override;
    void setCurrentTime(uint32_t t) override;

private:
    NodeHooks _h;
    int64_t _offset = 0; /* learned: epoch = now_ms / 1000 + _offset */
};

/* Seen-packet table that also counts how often own packets come back
 * (repeaters passing on an own channel message). */
class CountingTables : public SimpleMeshTables {
public:
    static const int WATCH = 8;
    bool wasSeen(const mesh::Packet *packet) override;
    /* Starts counting the repeats of @p packet for message @p seq. */
    void watch(const mesh::Packet *packet, uint32_t seq);
    /* Repeats heard since the last call, as (seq, count) through @p fn. */
    template <typename F> void drain(F fn)
    {
        for (Watch &w : _watch) {
            if (w.seq && w.fresh) {
                fn(w.seq, w.count);
                w.fresh = false;
            }
        }
    }

private:
    struct Watch {
        uint8_t hash[MAX_HASH_SIZE];
        uint32_t seq;
        uint8_t count;
        bool fresh;
    };
    Watch _watch[WATCH] = {};
    int _next = 0;
};

/* Built before BaseChatMesh, which uses the clock in its constructor. */
struct NodeParts {
    NodeParts(const RadioPort &port, const NodeHooks &hooks)
        : radio(port), clock(hooks), time(hooks), packets(16), hooks(hooks)
    {
    }
    PortRadio radio;
    HookClock clock;
    RandomSource rng;
    MeshTime time;
    CountingTables tables;
    StaticPoolPacketManager packets;
    NodeHooks hooks;
};

class Node : private NodeParts, public BaseChatMesh {
public:
    Node(const RadioPort &port, const NodeHooks &hooks);

    /* Identity: generated if @p identity is NULL. */
    void start(const uint8_t *identity, size_t len, const char *name);
    size_t identity(uint8_t *out, size_t size);
    void loop();

    const char *name() const { return _name; }
    void setName(const char *name);
    void selfKey(uint8_t out[MC_MESH_KEY_LEN]) const;
    void selfPub(uint8_t out[32]) const;
    bool advert();
    bool advertLocal();
    /* Forgets everything (contacts, own channels, messages, blocked names, the
     * name) and takes a new identity; the public channel stays. */
    void resetState();
    /* Position for adverts (none if not shared or 0/0). */
    void setPosition(int32_t lat_e6, int32_t lon_e6, bool share);

    /* Flood scope (region) for everything sent by flood; "" none. */
    void setScope(const char *name);
    /* Scope of a channel's floods: "" the node's, "*" none, else this region. */
    void setChannelScope(uint8_t slot, const char *name);
    /* Transport code of the last scoped flood, 0 if it had none (for tests). */
    uint16_t lastTransportCode() const { return _last_code; }
    /* Takes another identity (64-byte private key). False if it is not a
     * valid MeshCore key. Contacts stay (their shared secrets are recomputed);
     * logins, ping and requests end. @p scratch holds saveContacts(). */
    bool replaceIdentity(const uint8_t prv[64], uint8_t *scratch, size_t scratch_size);

    /* Login, status, telemetry, regions (see mc_mesh_login/request). */
    mc_err_t login(const uint8_t key[MC_MESH_KEY_LEN], const char *password);
    mc_err_t request(const uint8_t key[MC_MESH_KEY_LEN], uint8_t kind);
    void remote(mc_mesh_remote_t *out) const { *out = _remote; }
    bool session(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_session_t *out) const;
    bool logout(const uint8_t key[MC_MESH_KEY_LEN]);
    mc_err_t command(const uint8_t key[MC_MESH_KEY_LEN], const char *text);
    /* Decodes Cayenne LPP; returns the values found (stops at an unknown type). */
    static uint8_t decodeLpp(const uint8_t *data, size_t len, mc_mesh_reading_t *out, uint8_t max);

    /* Adds a contact by its key, or renames a known one; MC_ERR_FULL if full. */
    mc_err_t addContactKey(const uint8_t pub[32], const char *name, uint8_t type);
    /* Flags (all of them) and position of a known contact (import). */
    bool setContactExtra(const uint8_t pub[32], uint8_t flags, int32_t lat_e6, int32_t lon_e6);
    bool setPath(const uint8_t key[MC_MESH_KEY_LEN], const uint8_t *hashes, uint8_t n);
    mc_err_t ping(const uint8_t key[MC_MESH_KEY_LEN]);
    mc_err_t trace(const uint8_t key[MC_MESH_KEY_LEN]);
    void probe(mc_mesh_probe_t *out) const { *out = _probe; }

    size_t contactCount();
    bool contact(size_t index, mc_mesh_contact_t *out);
    bool contactInfo(const uint8_t key[MC_MESH_KEY_LEN], mc_mesh_contact_info_t *out);
    bool contactInfoAt(size_t index, mc_mesh_contact_info_t *out);
    bool setContactFlags(const uint8_t key[MC_MESH_KEY_LEN], uint8_t flags);
    uint8_t contactFlags(const uint8_t key[MC_MESH_KEY_LEN]);
    bool resetPath(const uint8_t key[MC_MESH_KEY_LEN]);
    bool removeContact(const uint8_t key[MC_MESH_KEY_LEN]);
    /* Stored form of the contacts (fixed records). */
    size_t saveContacts(uint8_t *out, size_t size);
    void loadContacts(const uint8_t *data, size_t len);

    mc_err_t send(const uint8_t key[MC_MESH_KEY_LEN], const char *text);
    mc_err_t sendChannel(uint8_t slot, const char *text);
    mc_err_t resend(uint32_t seq);

    /* Channels in slots 0..MC_MESH_CHANNELS-1; slot 0 is the public channel.
     * @p psk_b64: the key as base64 (16 or 32 bytes); NULL or "" makes one,
     * from the name for "#name" channels (as the MeshCore apps), else random. */
    mc_err_t channelAdd(const char *name, const char *psk_b64, uint8_t *slot);
    bool channel(uint8_t slot, mc_mesh_channel_t *out);
    mc_err_t channelRemove(uint8_t slot);
    mc_err_t channelRename(uint8_t slot, const char *name);
    /* Stored form of the own channels (slots 1..). */
    size_t saveChannels(uint8_t *out, size_t size);
    void loadChannels(const uint8_t *data, size_t len);

    /* Channel senders whose messages are dropped. */
    void setBlocked(const char (*names)[MC_MESH_NAME_MAX], size_t count);

    size_t messageCount() const { return _log_count; }
    bool message(size_t index, mc_mesh_message_t *out) const;
    void markRead(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN]);
    bool deleteMessage(uint32_t seq);
    size_t clearChat(uint8_t channel, const uint8_t key[MC_MESH_KEY_LEN]);
    /* Deletes messages of channel @p slot older than @p before (epoch); messages
     * without a plausible time (sender without a clock) stay. */
    size_t pruneChannel(uint8_t slot, uint32_t before);
    /* Stored form of the log; false from load if it does not fit this version. */
    size_t saveLog(uint8_t *out, size_t size) const;
    bool loadLog(const uint8_t *data, size_t len);
    /* Puts a stored log (a card inserted after the start) before the messages
     * since then; the oldest go if both do not fit. Stored messages get new
     * sequence numbers. False if it does not fit this version. */
    bool mergeLog(const uint8_t *data, size_t len);
    static size_t logBytes() { return 8 + sizeof(mc_mesh_message_t) * MC_MESH_LOG_MAX; }
    /* Set by every change of the log; cleared by the owner after saving. */
    bool logDirty() const { return _log_dirty; }
    void clearLogDirty() { _log_dirty = false; }
    void markLogDirty() { _log_dirty = true; }

protected:
    float getAirtimeBudgetFactor() const override { return 1.0f; }
    bool allowPacketForward(const mesh::Packet *) override { return false; } /* a client, not a repeater */
    void onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t *path) override;
    void onAdvertRecv(mesh::Packet *packet, const mesh::Identity &id, uint32_t timestamp, const uint8_t *app_data,
                      size_t app_data_len) override;
    void onContactsFull() override;
    ContactInfo *processAck(const uint8_t *data) override;
    void onContactPathUpdated(const ContactInfo &contact) override;
    void onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                       const char *text) override;
    void onCommandDataRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                           const char *text) override;
    void onCLICommandRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *, char *) override {}
    void onSignedMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                             const uint8_t *sender_prefix, const char *text) override;
    uint32_t calcFloodTimeoutMillisFor(uint32_t airtime) const override { return 500 + 16 * airtime; }
    uint32_t calcDirectTimeoutMillisFor(uint32_t airtime, uint8_t path_len) const override
    {
        return 500 + (airtime * 6 + 250) * ((path_len & 63) + 1);
    }
    void onSendTimeout() override {}
    void onChannelMessageRecv(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint32_t timestamp,
                              const char *text) override;
    uint8_t onContactRequest(const ContactInfo &contact, uint32_t sender_timestamp, const uint8_t *data, uint8_t len,
                             uint8_t *reply) override;
    bool onContactPathRecv(ContactInfo &from, uint8_t *in_path, uint8_t in_path_len, uint8_t *out_path,
                           uint8_t out_path_len, uint8_t extra_type, uint8_t *extra, uint8_t extra_len) override;
    void onTraceRecv(mesh::Packet *packet, uint32_t tag, uint32_t auth_code, uint8_t flags, const uint8_t *path_snrs,
                     const uint8_t *path_hashes, uint8_t path_len) override;
    void onContactResponse(const ContactInfo &contact, const uint8_t *data, uint8_t len) override;
    void sendFloodScoped(const mesh::GroupChannel &channel, mesh::Packet *pkt, uint32_t delay_millis) override;
    void sendFloodScoped(const ContactInfo &recipient, mesh::Packet *pkt, uint32_t delay_millis) override;

private:
    struct Session {
        uint8_t key[MC_MESH_KEY_LEN];
        bool used, admin;
        uint8_t permissions;
        uint32_t since;
    };
    static const int SESSIONS = 8;

    /* A flood with the scope's transport code (none without a scope); while a
     * channel message is sent, with that channel's scope. */
    void floodScoped(mesh::Packet *pkt, uint32_t delay_millis);
    void remoteStart(uint8_t kind, const uint8_t key[MC_MESH_KEY_LEN], uint32_t tag, uint32_t timeout);
    void remoteDone(uint8_t state);
    struct Pending {
        uint32_t ack;
        uint32_t seq;
        uint32_t deadline;
    };

    mc_mesh_message_t *logNew();
    void logChanged(const mc_mesh_message_t *m);
    mc_mesh_message_t *findSeq(uint32_t seq);
    bool inChat(const mc_mesh_message_t &m, uint8_t channel, const uint8_t *key) const;
    bool channelUsed(uint8_t slot);
    bool isBlocked(const char *name) const;
    bool mentionsMe(const char *text) const;
    mc_err_t sendAttempt(mc_mesh_message_t *m);
    void trackAck(uint32_t ack, uint32_t seq, uint32_t timeout);

    char _name[MC_MESH_NAME_MAX];
    char _blocked[MC_MESH_BLOCKED_MAX][MC_MESH_NAME_MAX] = {};
    size_t _blocked_count = 0;

    mc_mesh_message_t _log[MC_MESH_LOG_MAX]; /* oldest first */
    size_t _log_count = 0;
    uint32_t _seq = 0;
    bool _log_dirty = false;
    uint32_t _pending_channel_seq = 0; /* message whose flood packet is being sent */
    int _pending_channel_slot = -1;    /* its channel */
    Pending _pending[8] = {};
    int32_t _lat = 0, _lon = 0;
    bool _share_pos = false;
    mc_mesh_probe_t _probe = {};
    uint32_t _probe_tag = 0, _probe_start = 0, _probe_deadline = 0;
    mc_mesh_remote_t _remote = {};
    uint32_t _remote_tag = 0, _remote_start = 0, _remote_deadline = 0;
    Session _sessions[SESSIONS] = {};
    bool _scoped = false;
    uint8_t _scope_key[16] = {};
    uint8_t _chan_scope[MC_MESH_CHANNELS] = {}; /* 0 the node's, 1 none, 2 own key below */
    uint8_t _chan_scope_key[MC_MESH_CHANNELS][16] = {};
    uint16_t _last_code = 0;
    mesh::Packet *selfAdvert();
};

} // namespace mosscode
