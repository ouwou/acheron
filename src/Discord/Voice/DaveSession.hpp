#pragma once

#include <QObject>
#include <QHash>

#include <functional>
#include <memory>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <unordered_map>
#include <vector>

#include <dave/dave_interfaces.h>

#include "Core/Snowflake.hpp"

namespace mlspp {
struct SignaturePrivateKey;
}

namespace Acheron {
namespace Discord {
namespace Voice {

// one who left is in the roster changes without a key
[[nodiscard]] bool bringsNewKeys(const discord::dave::RosterMap &changes);

class DaveSession : public QObject
{
    Q_OBJECT
public:
    using TransitionId = discord::dave::TransitionId;

    DaveSession(Core::Snowflake channelId, Core::Snowflake userId,
                const QHash<quint32, uint64_t> &ssrcMap, QObject *parent = nullptr);
    ~DaveSession() override;

    // the session description's dave_protocol_version
    void init(uint16_t protocolVersion);

    void onExternalSenderPackage(const QByteArray &package);
    void onProposals(const QByteArray &proposals);
    void onAnnounceCommitTransition(TransitionId transitionId, const QByteArray &commit);
    void onWelcome(TransitionId transitionId, const QByteArray &welcome);
    void onPrepareTransition(TransitionId transitionId, uint16_t protocolVersion);
    void onExecuteTransition(TransitionId transitionId);
    void onPrepareEpoch(uint64_t epoch, uint16_t protocolVersion);

    [[nodiscard]] size_t maxCiphertextSize(discord::dave::MediaType type, size_t frameSize);
    [[nodiscard]] std::optional<size_t> encrypt(discord::dave::MediaType type, quint32 ssrc, std::span<const uint8_t> frame, std::span<uint8_t> out);
    [[nodiscard]] size_t maxPlaintextSize(discord::dave::MediaType type, quint32 ssrc, size_t frameSize);
    [[nodiscard]] std::optional<size_t> decrypt(discord::dave::MediaType type, quint32 ssrc, std::span<const uint8_t> frame, std::span<uint8_t> out);

    [[nodiscard]] bool isDaveEnabled() const;
    // end-to-end encryption is on but there's no key of our own yet, so nothing can be sent
    [[nodiscard]] bool awaitsKeys() const;

    using FingerprintCallback = std::function<void(const std::vector<uint8_t> &)>;
    void getPairwiseFingerprint(const std::string &userId, FingerprintCallback callback) const;

    std::vector<uint8_t> lastEpochAuthenticator() const;

    void setLocalSsrc(quint32 ssrc);
    void setLocalVideoCodec(quint32 ssrc, discord::dave::Codec codec);
    void addUser(Core::Snowflake userId);
    // before the user's ssrcs leave the ssrc map
    void removeUser(Core::Snowflake userId);
    // after the ssrc went into the ssrc map
    void onSsrcAssigned(quint32 ssrc);

signals:
    void sendKeyPackage(const QByteArray &keyPackage);
    void sendCommitWelcome(const QByteArray &commitWelcome);
    void sendReadyForTransition(int transitionId);
    void sendInvalidCommitWelcome(int transitionId);
    void repeatedInvalidCommitWelcomes(int count);
    void joinedGroup();
    void daveStateChanged(bool enabled);
    // its receivers can read nothing until the next key frame, which the official client then asks for
    void newKeysNeedKeyframe();

private:
    struct PreparedTransition
    {
        uint16_t protocolVersion = 0;
        bool bringsKeys = false;
    };

    void prepareEpoch(uint64_t epoch, uint16_t protocolVersion);
    void prepareTransition(TransitionId transitionId, uint16_t protocolVersion, bool bringsKeys);
    void executeTransition(TransitionId transitionId);
    [[nodiscard]] bool isOutsidePreparedRange(TransitionId transitionId) const;
    [[nodiscard]] bool isAfterLastExecuted(TransitionId candidate, TransitionId executing) const;
    void maybeSendReadyForTransition(TransitionId transitionId);
    bool flagInvalidCommitWelcome(TransitionId transitionId);
    void sendNewKeyPackage();
    [[nodiscard]] std::unique_ptr<discord::dave::IKeyRatchet> keyRatchetOf(uint64_t userId, uint16_t protocolVersion) const;
    void setUpDecryptor(quint32 ssrc, discord::dave::IDecryptor &decryptor, uint16_t protocolVersion);
    discord::dave::IDecryptor *decryptorFor(quint32 ssrc);

    std::unique_ptr<discord::dave::mls::ISession> mlsSession;
    std::unique_ptr<discord::dave::IEncryptor> daveEncryptor;
    std::unordered_map<quint32, std::unique_ptr<discord::dave::IDecryptor>> daveDecryptors;

    Core::Snowflake channelId;
    Core::Snowflake userId;

    std::map<TransitionId, PreparedTransition> preparedTransitions;
    std::optional<TransitionId> latestPrepared;
    std::optional<TransitionId> latestExecuted;
    uint16_t latestPreparedVersion = discord::dave::kDisabledVersion;
    int consecutiveInvalidMessages = 0;

    const QHash<quint32, uint64_t> &ssrcMap;

    std::shared_ptr<::mlspp::SignaturePrivateKey> transientKey;
};

} // namespace Voice
} // namespace Discord
} // namespace Acheron
