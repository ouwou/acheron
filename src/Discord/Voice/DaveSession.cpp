#include "DaveSession.hpp"

#include <algorithm>
#include <utility>

#include "Core/Logging.hpp"

namespace Acheron {
namespace Discord {
namespace Voice {

namespace {

constexpr uint64_t NEW_GROUP_EPOCH = 1;
constexpr int MAX_CONSECUTIVE_INVALID_MESSAGES = 5;

QByteArray toByteArray(const std::vector<uint8_t> &bytes)
{
    return QByteArray(reinterpret_cast<const char *>(bytes.data()), static_cast<qsizetype>(bytes.size()));
}

std::vector<uint8_t> toBytes(const QByteArray &bytes)
{
    return std::vector<uint8_t>(bytes.begin(), bytes.end());
}

} // namespace

bool bringsNewKeys(const discord::dave::RosterMap &changes)
{
    return std::any_of(changes.begin(), changes.end(), [](const auto &member) { return !member.second.empty(); });
}

DaveSession::DaveSession(Core::Snowflake channelId, Core::Snowflake userId,
                         const QHash<quint32, uint64_t> &ssrcMap, QObject *parent)
    : QObject(parent),
      daveEncryptor(discord::dave::CreateEncryptor()),
      channelId(channelId),
      userId(userId),
      ssrcMap(ssrcMap)
{
    mlsSession = discord::dave::mls::CreateSession(
            nullptr,
            "",
            [](const std::string &reason, const std::string &detail) {
                qCWarning(LogDave) << "MLS failure:" << QString::fromStdString(reason)
                                   << QString::fromStdString(detail);
            });
}

DaveSession::~DaveSession() = default;

void DaveSession::init(uint16_t protocolVersion)
{
    qCInfo(LogDave) << "DAVE protocol init: channel =" << channelId << "protocol version =" << protocolVersion;

    if (protocolVersion == discord::dave::kDisabledVersion) {
        onPrepareTransition(discord::dave::kInitTransitionId, protocolVersion);
        return;
    }
    prepareEpoch(NEW_GROUP_EPOCH, protocolVersion);
    sendNewKeyPackage();
}

void DaveSession::onExternalSenderPackage(const QByteArray &package)
{
    qCInfo(LogDave) << "Received external sender package, size =" << package.size();
    mlsSession->SetExternalSender(toBytes(package));
}

void DaveSession::onProposals(const QByteArray &proposals)
{
    qCInfo(LogDave) << "Received proposals, size =" << proposals.size();

    const std::optional<std::vector<uint8_t>> commitWelcome = mlsSession->ProcessProposals(toBytes(proposals));
    if (!commitWelcome)
        return;
    qCInfo(LogDave) << "Sending commit+welcome, size =" << commitWelcome->size();
    emit sendCommitWelcome(toByteArray(*commitWelcome));
}

void DaveSession::onAnnounceCommitTransition(TransitionId transitionId, const QByteArray &commit)
{
    qCInfo(LogDave) << "Received MLS commit for transition" << transitionId << "size =" << commit.size();

    const discord::dave::RosterVariant result = mlsSession->ProcessCommit(toBytes(commit));
    if (std::holds_alternative<discord::dave::ignored_t>(result)) {
        qCDebug(LogDave) << "ProcessCommit ignored (soft reject)";
        return;
    }

    const auto *roster = std::get_if<discord::dave::RosterMap>(&result);
    if (!roster) {
        qCWarning(LogDave) << "Failed to process MLS commit for transition" << transitionId;
        if (flagInvalidCommitWelcome(transitionId))
            init(mlsSession->GetProtocolVersion());
        return;
    }

    qCInfo(LogDave) << "ProcessCommit succeeded, roster changes =" << roster->size();
    prepareTransition(transitionId, mlsSession->GetProtocolVersion(), bringsNewKeys(*roster));
    consecutiveInvalidMessages = 0;
    emit joinedGroup();
    maybeSendReadyForTransition(transitionId);
}

void DaveSession::onWelcome(TransitionId transitionId, const QByteArray &welcome)
{
    qCInfo(LogDave) << "Received MLS welcome for transition" << transitionId << "size =" << welcome.size();

    const std::optional<discord::dave::RosterMap> roster = mlsSession->ProcessWelcome(toBytes(welcome));
    if (!roster) {
        qCWarning(LogDave) << "Failed to process MLS welcome for transition" << transitionId;
        if (flagInvalidCommitWelcome(transitionId))
            sendNewKeyPackage();
        return;
    }

    qCInfo(LogDave) << "ProcessWelcome succeeded, roster size =" << roster->size();
    prepareTransition(transitionId, mlsSession->GetProtocolVersion(), true);
    consecutiveInvalidMessages = 0;
    emit joinedGroup();
    maybeSendReadyForTransition(transitionId);
}

void DaveSession::onPrepareTransition(TransitionId transitionId, uint16_t protocolVersion)
{
    qCInfo(LogDave) << "Preparing DAVE protocol transition" << transitionId << "protocol version =" << protocolVersion;

    if (transitionId == discord::dave::kInitTransitionId) {
        preparedTransitions.clear();
        latestPrepared.reset();
        latestExecuted.reset();
    }
    prepareTransition(transitionId, protocolVersion, false);
    maybeSendReadyForTransition(transitionId);
}

void DaveSession::onExecuteTransition(TransitionId transitionId)
{
    qCInfo(LogDave) << "Executing DAVE protocol transition" << transitionId;
    executeTransition(transitionId);
}

void DaveSession::onPrepareEpoch(uint64_t epoch, uint16_t protocolVersion)
{
    prepareEpoch(epoch, protocolVersion);
    if (epoch == NEW_GROUP_EPOCH)
        sendNewKeyPackage();
}

void DaveSession::prepareEpoch(uint64_t epoch, uint16_t protocolVersion)
{
    qCInfo(LogDave) << "Preparing secure frames epoch" << epoch << "protocol version =" << protocolVersion;

    if (epoch != NEW_GROUP_EPOCH) {
        mlsSession->SetProtocolVersion(protocolVersion);
        return;
    }
    mlsSession->Init(protocolVersion, static_cast<uint64_t>(channelId), std::to_string(static_cast<uint64_t>(userId)), transientKey);
    latestPreparedVersion = protocolVersion;
    emit daveStateChanged(isDaveEnabled());
}

// receivers move to the new keys right away, our own sending waits for the execute
void DaveSession::prepareTransition(TransitionId transitionId, uint16_t protocolVersion, bool bringsKeys)
{
    for (auto &[ssrc, decryptor] : daveDecryptors)
        setUpDecryptor(ssrc, *decryptor, protocolVersion);

    preparedTransitions.try_emplace(transitionId, PreparedTransition{ protocolVersion, bringsKeys });
    if (transitionId == discord::dave::kInitTransitionId)
        executeTransition(transitionId);

    latestPrepared = transitionId;
    latestPreparedVersion = protocolVersion;
}

void DaveSession::executeTransition(TransitionId transitionId)
{
    if (isOutsidePreparedRange(transitionId)) {
        qCWarning(LogDave) << "Transition" << transitionId << "is outside the range (" << *latestExecuted << "-" << *latestPrepared << "], ignoring";
        return;
    }
    const auto executing = preparedTransitions.find(transitionId);
    if (executing == preparedTransitions.end()) {
        qCWarning(LogDave) << "Transition" << transitionId << "not found, ignoring";
        return;
    }
    const PreparedTransition transition = executing->second;
    preparedTransitions.erase(executing);

    if (transition.protocolVersion == discord::dave::kDisabledVersion) {
        qCInfo(LogDave) << "Resetting MLS session since DAVE protocol is disabled";
        mlsSession->Reset();
    }

    std::unique_ptr<discord::dave::IKeyRatchet> ownRatchet = keyRatchetOf(static_cast<uint64_t>(userId), transition.protocolVersion);
    qCInfo(LogDave) << "Setting encryptor key ratchet from transition" << transitionId << "for protocol version" << transition.protocolVersion;
    daveEncryptor->SetPassthroughMode(!ownRatchet && transition.protocolVersion == discord::dave::kDisabledVersion);
    daveEncryptor->SetKeyRatchet(std::move(ownRatchet));
    emit daveStateChanged(isDaveEnabled());

    bool bringsKeys = transition.bringsKeys;
    if (latestExecuted) {
        for (auto it = preparedTransitions.begin(); it != preparedTransitions.end();) {
            if (isAfterLastExecuted(it->first, transitionId)) {
                bringsKeys = bringsKeys || it->second.bringsKeys;
                it = preparedTransitions.erase(it);
            } else {
                ++it;
            }
        }
    }
    latestExecuted = transitionId;

    if (bringsKeys)
        emit newKeysNeedKeyframe();
}

// ids wrap, so only (last executed, last prepared] can still be executed
bool DaveSession::isOutsidePreparedRange(TransitionId transitionId) const
{
    if (transitionId == discord::dave::kInitTransitionId || !latestExecuted || !latestPrepared)
        return false;
    const TransitionId executed = *latestExecuted;
    const TransitionId prepared = *latestPrepared;
    if (prepared >= executed)
        return transitionId <= executed || transitionId > prepared;
    return transitionId > prepared && transitionId <= executed;
}

bool DaveSession::isAfterLastExecuted(TransitionId candidate, TransitionId executing) const
{
    const TransitionId executed = *latestExecuted;
    if (executing >= executed)
        return candidate > executed && candidate <= executing;
    return candidate > executed || candidate <= executing;
}

void DaveSession::maybeSendReadyForTransition(TransitionId transitionId)
{
    if (transitionId == discord::dave::kInitTransitionId)
        return;
    emit sendReadyForTransition(transitionId);
}

bool DaveSession::flagInvalidCommitWelcome(TransitionId transitionId)
{
    if (++consecutiveInvalidMessages >= MAX_CONSECUTIVE_INVALID_MESSAGES) {
        qCWarning(LogDave) << consecutiveInvalidMessages << "consecutive invalid MLS commit/welcome messages";
        emit repeatedInvalidCommitWelcomes(std::exchange(consecutiveInvalidMessages, 0));
        return false;
    }
    qCInfo(LogDave) << "Flagging invalid MLS commit/welcome for transition" << transitionId;
    emit sendInvalidCommitWelcome(transitionId);
    return true;
}

void DaveSession::sendNewKeyPackage()
{
    const std::vector<uint8_t> keyPackage = mlsSession->GetMarshalledKeyPackage();
    if (keyPackage.empty())
        return;
    qCInfo(LogDave) << "Sending MLS key package, size =" << keyPackage.size();
    emit sendKeyPackage(toByteArray(keyPackage));
}

std::unique_ptr<discord::dave::IKeyRatchet> DaveSession::keyRatchetOf(uint64_t user, uint16_t protocolVersion) const
{
    if (protocolVersion == discord::dave::kDisabledVersion)
        return nullptr;
    return mlsSession->GetKeyRatchet(std::to_string(user));
}

void DaveSession::setUpDecryptor(quint32 ssrc, discord::dave::IDecryptor &decryptor, uint16_t protocolVersion)
{
    const auto user = ssrcMap.constFind(ssrc);
    decryptor.TransitionToPassthroughMode(protocolVersion == discord::dave::kDisabledVersion);
    decryptor.TransitionToKeyRatchet(user == ssrcMap.constEnd() ? nullptr : keyRatchetOf(user.value(), protocolVersion));
}

size_t DaveSession::maxCiphertextSize(discord::dave::MediaType type, size_t frameSize)
{
    return daveEncryptor->GetMaxCiphertextByteSize(type, frameSize);
}

std::optional<size_t> DaveSession::encrypt(discord::dave::MediaType type, quint32 ssrc, std::span<const uint8_t> frame, std::span<uint8_t> out)
{
    size_t written = 0;
    const auto result = daveEncryptor->Encrypt(type, ssrc, discord::dave::ArrayView<const uint8_t>(frame.data(), frame.size()), discord::dave::ArrayView<uint8_t>(out.data(), out.size()), &written);
    if (result == discord::dave::IEncryptor::Success)
        return written;
    qCWarning(LogDave) << "DAVE encrypt failed: result =" << static_cast<int>(result) << "frameSize =" << frame.size();
    return std::nullopt;
}

size_t DaveSession::maxPlaintextSize(discord::dave::MediaType type, quint32 ssrc, size_t frameSize)
{
    return decryptorFor(ssrc)->GetMaxPlaintextByteSize(type, frameSize);
}

std::optional<size_t> DaveSession::decrypt(discord::dave::MediaType type, quint32 ssrc, std::span<const uint8_t> frame, std::span<uint8_t> out)
{
    size_t written = 0;
    const auto result = decryptorFor(ssrc)->Decrypt(type, discord::dave::ArrayView<const uint8_t>(frame.data(), frame.size()), discord::dave::ArrayView<uint8_t>(out.data(), out.size()), &written);
    if (result == discord::dave::IDecryptor::Success)
        return written;

    static constexpr const char *RESULT_NAMES[] = { "Success", "DecryptionFailure", "MissingKeyRatchet", "InvalidNonce", "MissingCryptor" };
    const auto index = static_cast<size_t>(result);
    const bool hasMagicMarker = frame.size() >= 2 && frame[frame.size() - 2] == 0xFA && frame.back() == 0xFA;
    qCDebug(LogDave) << "DAVE decrypt failed: SSRC =" << ssrc << "result =" << (index < std::size(RESULT_NAMES) ? RESULT_NAMES[index] : "Unknown") << "frameSize =" << frame.size() << "hasMagicMarker =" << hasMagicMarker;
    return std::nullopt;
}

bool DaveSession::isDaveEnabled() const
{
    return !daveEncryptor->IsPassthroughMode() && daveEncryptor->HasKeyRatchet();
}

bool DaveSession::awaitsKeys() const
{
    return !daveEncryptor->IsPassthroughMode() && !daveEncryptor->HasKeyRatchet();
}

discord::dave::IDecryptor *DaveSession::decryptorFor(quint32 ssrc)
{
    auto it = daveDecryptors.find(ssrc);
    if (it != daveDecryptors.end())
        return it->second.get();

    std::unique_ptr<discord::dave::IDecryptor> decryptor = discord::dave::CreateDecryptor();
    setUpDecryptor(ssrc, *decryptor, latestPreparedVersion);
    qCDebug(LogDave) << "Created decryptor for SSRC =" << ssrc << "known user =" << ssrcMap.contains(ssrc);
    return daveDecryptors.emplace(ssrc, std::move(decryptor)).first->second.get();
}

void DaveSession::setLocalSsrc(quint32 ssrc)
{
    daveEncryptor->AssignSsrcToCodec(ssrc, discord::dave::Codec::Opus);
}

void DaveSession::setLocalVideoCodec(quint32 ssrc, discord::dave::Codec codec)
{
    daveEncryptor->AssignSsrcToCodec(ssrc, codec);
}

void DaveSession::addUser(Core::Snowflake user)
{
    mlsSession->AddRecognizedUser(std::to_string(static_cast<uint64_t>(user)));
}

void DaveSession::removeUser(Core::Snowflake user)
{
    mlsSession->RemoveRecognizedUser(std::to_string(static_cast<uint64_t>(user)));
    for (auto it = ssrcMap.constBegin(); it != ssrcMap.constEnd(); ++it) {
        if (it.value() == static_cast<uint64_t>(user))
            daveDecryptors.erase(it.key());
    }
}

void DaveSession::onSsrcAssigned(quint32 ssrc)
{
    const auto decryptor = daveDecryptors.find(ssrc);
    if (decryptor != daveDecryptors.end())
        setUpDecryptor(ssrc, *decryptor->second, latestPreparedVersion);
}

void DaveSession::getPairwiseFingerprint(const std::string &user, FingerprintCallback callback) const
{
    if (!isDaveEnabled()) {
        callback({});
        return;
    }
    mlsSession->GetPairwiseFingerprint(0, user, std::move(callback));
}

std::vector<uint8_t> DaveSession::lastEpochAuthenticator() const
{
    if (!isDaveEnabled())
        return {};
    return mlsSession->GetLastEpochAuthenticator();
}

} // namespace Voice
} // namespace Discord
} // namespace Acheron
