#pragma once
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "common/api/protocol/Protocol.h"
#include "common/lib/buffer/Buffer.h"
#include "shared/api/net-client/NetClient.h"

namespace coop {

struct PeerInfo {
    uint8_t id = 0;
    std::string name;
    bool isHost = false;
    uint16_t ping = 0;
};

// Network session of the local client: connection lifecycle, handshake, player list and
// routing of game messages to the registered handlers.
class Session {
public:
    enum class State { Offline, Connecting, Online, Failed };
    using Handler = void (*)(uint8_t from, Reader& r);

    // hostToken: what the server we started gave its host (Flow), empty when joining another's
    void Connect(const std::string& host, uint16_t port, const std::string& nick, const std::string& password,
                 const std::string& hostToken);
    void Disconnect(const std::string& reason = "");
    // The game closes: the connection ends as a leave (what is queued goes first), with no word to the modules, whose
    // world goes with the game.
    void Close();
    void Update();  // once per frame, game thread

    State GetState() const { return m_state; }
    bool Online() const { return m_state == State::Online; }
    bool IsHost() const { return Online() && m_hostId == m_myId; }
    uint8_t MyId() const { return m_myId; }
    uint8_t HostId() const { return m_hostId; }
    const std::string& FailReason() const { return m_failReason; }
    // the last session ended by the network: no kick, no stop of the server, not our own leaving
    bool Dropped() const { return m_dropped; }
    const std::string& ServerName() const { return m_serverName; }
    bool FriendlyFire() const { return Online() && m_friendlyFire; }  // the host let the players hurt each other
    bool PartnerTeleport() const { return m_partnerTeleport; }  // the host let its partners use /tp and /tphere
    bool SharedLife() const { return Online() && m_sharedLife; }  // a partner's death fails the host's story mission
    bool PartnerCheats() const { return m_partnerCheats; }  // the host let its partners use cheat codes
    // hard mode, the host's choices: the damage our player takes in percent, the team's lives in a story mission (0 =
    // unlimited) and no cheat codes for anybody
    int DamageTaken() const { return Online() ? m_damageTaken : 100; }
    int MissionLives() const { return Online() ? m_missionLives : 0; }
    bool NoCheats() const { return Online() && m_noCheats; }
    // hard mode: story-mission enemies' health in percent and sharper aim (features/hard-mode), shared wanted stars
    int EnemyHealth() const { return Online() ? m_enemyHealth : 100; }
    bool SharpAim() const { return Online() && m_sharpAim; }
    bool SharedWanted() const { return Online() && m_sharedWanted; }
    int ExtraEnemies() const { return Online() ? m_extraEnemies : 0; }  // more story-mission enemies, in percent
    int NoHealing() const { return Online() ? m_noHealing : 0; }  // story missions: no health gains (1), nor armour (2)
    // a stray bullet's share of damage on a teammate, in percent (100: in full); friendly fire alone hurts at all
    int StrayDamage() const { return Online() ? m_strayDamage : 100; }
    int DownTime() const { return Online() ? m_downTime : 0; }  // seconds a fallen player lies downed in a story mission
    bool WeaponBalance() const { return Online() && m_weaponBalance; }  // the players' guns: co-op values (features/weapons)
    bool DownEverywhere() const { return Online() && m_downEverywhere; }   // the downed state outside story missions too
    bool ToughEverywhere() const { return Online() && m_toughEverywhere; }  // police and gangs tougher outside missions too
    bool BodyBuilds() const { return Online() && m_bodyBuilds; }  // body builds and the skin buff (features/body)
    bool Classes() const { return Online() && m_classes; }  // the players pick classes (features/classes)
    uint8_t ClassOf(uint8_t id) const;                      // a player's class (ours too), CLASS_NONE when not known
    void SendClass(uint8_t cls);                            // our pick, to the server (it tells everyone back)
    // the host plays on a phone (its server says so): its world comes as no PC save (entities/session Flow, host-vars)
    bool PhoneHost() const { return Online() && m_phoneHost; }
    const std::map<uint8_t, PeerInfo>& Peers() const { return m_peers; }
    const PeerInfo* Peer(uint8_t id) const;
    std::string PeerName(uint8_t id) const;
    uint32_t Rtt() const { return m_net.Rtt(); }
    NetClient& Net() { return m_net; }

    void Send(uint8_t channel, const Writer& w) { m_net.Send(channel, w); }
    void SendChat(const std::string& text);

    void SetHandler(uint8_t msgId, Handler h) { m_handlers[msgId] = h; }

    // Callbacks for the game flow
    std::function<void()> onOnline;                         // handshake completed
    std::function<void(const std::string&)> onOffline;      // connection closed (reason)
    std::function<void(const std::vector<uint8_t>&, const std::string&)> onWorld;  // world save received
    std::function<void()> onWorldNone;                      // server has no world yet
    std::function<void()> onWorldNewGame;                   // the host's prologue is over: start a new game, join it
    std::function<void()> onWorldWait;                      // the host plays a new game's prologue: wait
    std::function<void()> onWorldWanted;                    // host: a partner needs a fresh snapshot
    std::function<void(const std::vector<uint8_t>&, uint32_t)> onProfile;  // the profile, the host's game it is of
    std::function<void(uint8_t id)> onPeerJoin;
    std::function<void(uint8_t id, uint8_t cls, uint8_t was)> onClass;  // S_CLASS: a player's class came or changed
    std::function<void(uint8_t id)> onPeerLeave;
    std::function<void(uint8_t newHost)> onHostChanged;
    std::function<void(const std::string&)> onInvite;      // the server learned its invite code
    uint32_t (*nameColour)(uint8_t id) = nullptr;           // a player's nickname in the chat (ARGB; entities/player)
    const std::string& InviteCode() const { return m_inviteCode; }

    // The host's shared skins (Welcome::content; features/server-skins asks for what it lacks): the list, the file
    // being received (its place, bytes so far, of how many; -1 when none) and the callback for each whole, checked file
    const std::vector<proto::Welcome::ContentFile>& Content() const { return m_content; }
    int ContentAt() const { return m_contentAt; }
    uint32_t ContentRecv() const { return m_contentRecv; }
    std::function<void(uint8_t at, const std::vector<uint8_t>& bytes)> onContentFile;

    // World transfer progress (0..1) while downloading, -1 when idle.
    float WorldProgress() const { return m_worldExpected ? (float)m_worldRecv / (float)m_worldExpected : -1.0f; }

private:
    void HandleService(uint8_t id, Reader& r);

    NetClient m_net;
    State m_state = State::Offline;
    std::string m_failReason;
    bool m_dropped = false;
    std::string m_nick, m_password, m_hostToken;
    uint32_t m_connection = 0;  // counts Disconnect(): Update tells its own connection's end from a later one's
    uint8_t m_myId = 255, m_hostId = 255;
    std::string m_serverName;
    bool m_friendlyFire = false;
    bool m_partnerTeleport = true;
    bool m_sharedLife = false;
    bool m_partnerCheats = true;
    bool m_phoneHost = false;
    int m_damageTaken = 100;
    int m_missionLives = 0;
    bool m_noCheats = false;
    int m_enemyHealth = 100;
    bool m_sharpAim = false;
    bool m_sharedWanted = false;
    int m_extraEnemies = 0;
    int m_noHealing = 0;
    int m_strayDamage = 100;
    int m_downTime = 0;
    bool m_weaponBalance = false;
    bool m_downEverywhere = false;
    bool m_toughEverywhere = false;
    bool m_classes = false;
    bool m_bodyBuilds = false;
    std::map<uint8_t, uint8_t> m_playerClasses;  // by player id, ours included
    std::string m_inviteCode;
    std::map<uint8_t, PeerInfo> m_peers;
    Handler m_handlers[256] = {};
    std::vector<NetClient::Packet> m_inbox;
    // world download
    std::vector<uint8_t> m_world;
    uint32_t m_worldExpected = 0, m_worldRecv = 0, m_worldCrc = 0;
    int m_worldRetries = 0;  // damaged worlds asked for again in a row
    std::string m_worldLabel;
    // shared skins
    std::vector<proto::Welcome::ContentFile> m_content;
    std::vector<uint8_t> m_contentData;
    int m_contentAt = -1;
    uint32_t m_contentRecv = 0, m_contentCrc = 0;
};

Session& Net();

}  // namespace coop
