/*
 * One MeshCore node: the BaseChatMesh of MeshCore on a radio port, with the
 * message log and delivery tracking. The OS runs one (mc_mesh.cpp); tests run
 * two on a loopback radio.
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

/* What a node tells its owner. */
struct NodeHooks {
    void *ctx;
    void (*contacts_changed)(void *ctx);
    void (*message)(void *ctx, const mc_mesh_message_t *msg);
    uint32_t (*now_ms)(void *ctx);
    uint32_t (*epoch)(void *ctx); /* 0 if the wall clock is unknown */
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
    SimpleMeshTables tables;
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
    bool advert();

    size_t contactCount();
    bool contact(size_t index, mc_mesh_contact_t *out);
    bool removeContact(const uint8_t key[MC_MESH_KEY_LEN]);
    /* Stored form of the contacts (fixed records). */
    size_t saveContacts(uint8_t *out, size_t size);
    void loadContacts(const uint8_t *data, size_t len);

    mc_err_t send(const uint8_t key[MC_MESH_KEY_LEN], const char *text);
    mc_err_t sendChannel(uint8_t slot, const char *text);

    /* Channels in slots 0..MC_MESH_CHANNELS-1; slot 0 is the public channel.
     * @p psk_b64: the key as base64 (16 or 32 bytes); NULL or "" makes one,
     * from the name for "#name" channels (as the MeshCore apps), else random. */
    mc_err_t channelAdd(const char *name, const char *psk_b64, uint8_t *slot);
    bool channel(uint8_t slot, mc_mesh_channel_t *out);
    mc_err_t channelRemove(uint8_t slot);
    /* Stored form of the own channels (slots 1..). */
    size_t saveChannels(uint8_t *out, size_t size);
    void loadChannels(const uint8_t *data, size_t len);

    size_t messageCount() const { return _log_count; }
    bool message(size_t index, mc_mesh_message_t *out) const;

protected:
    float getAirtimeBudgetFactor() const override { return 1.0f; }
    bool allowPacketForward(const mesh::Packet *) override { return false; } /* a client, not a repeater */
    void onDiscoveredContact(ContactInfo &contact, bool is_new, uint8_t path_len, const uint8_t *path) override;
    ContactInfo *processAck(const uint8_t *data) override;
    void onContactPathUpdated(const ContactInfo &contact) override;
    void onMessageRecv(const ContactInfo &from, mesh::Packet *pkt, uint32_t sender_timestamp,
                       const char *text) override;
    void onCommandDataRecv(const ContactInfo &, mesh::Packet *, uint32_t, const char *) override {}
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
    uint8_t onContactRequest(const ContactInfo &, uint32_t, const uint8_t *, uint8_t, uint8_t *) override
    {
        return 0;
    }
    void onContactResponse(const ContactInfo &, const uint8_t *, uint8_t) override {}

private:
    struct Pending {
        uint32_t ack;
        uint32_t seq;
        uint32_t deadline;
    };

    mc_mesh_message_t *logNew();
    void logChanged(const mc_mesh_message_t *m);
    mc_mesh_message_t *findSeq(uint32_t seq);
    bool channelUsed(uint8_t slot);

    char _name[MC_MESH_NAME_MAX];

    mc_mesh_message_t _log[MC_MESH_LOG_MAX];
    size_t _log_head = 0, _log_count = 0; /* _log_head: next slot */
    uint32_t _seq = 0;
    Pending _pending[8] = {};
};

} // namespace mosscode
