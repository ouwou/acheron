#include "UserManager.hpp"

#include "Logging.hpp"
#include "RelationshipManager.hpp"
#include "Discord/CdnUrls.hpp"

namespace Acheron {
namespace Core {

UserManager::UserManager(Snowflake accountId, QObject *parent)
    : QObject(parent), userRepo(accountId), memberRepo(accountId)
{
}

UserManager::~UserManager() {}

std::optional<Discord::User> UserManager::getUser(Snowflake userId)
{
    if (auto *user = userCache.object(userId))
        return *user;

    auto dbUser = userRepo.getUser(userId);
    if (!dbUser.has_value())
        return std::nullopt;

    userCache.insert(userId, new Discord::User(dbUser.value()));
    return dbUser;
}

std::optional<Discord::Member> UserManager::getMember(Snowflake guildId, Snowflake userId)
{
    MemberKey key{ guildId, userId };

    if (auto *member = memberCache.object(key))
        return *member;

    auto dbMember = memberRepo.getMember(guildId, userId);
    auto dbUser = userRepo.getUser(userId);
    if (!dbMember.has_value() || !dbUser.has_value())
        return std::nullopt;

    dbMember->user = dbUser.value();
    memberCache.insert(key, new Discord::Member(dbMember.value()));
    return dbMember;
}

std::optional<QList<Snowflake>> UserManager::getMemberRoles(Snowflake guildId, Snowflake userId)
{
    if (auto *member = memberCache.object(MemberKey{ guildId, userId }))
        return member->roles.hasValue() ? member->roles.get() : QList<Snowflake>{};

    auto dbMember = memberRepo.getMember(guildId, userId);
    if (!dbMember.has_value())
        return std::nullopt;
    return dbMember->roles.hasValue() ? dbMember->roles.get() : QList<Snowflake>{};
}

QList<Discord::Member> UserManager::getKnownMembers(Snowflake guildId)
{
    return memberRepo.getMembersWithUsers(guildId);
}

void UserManager::setRelationshipManager(RelationshipManager *manager)
{
    relationshipManager = manager;
}

QString UserManager::getNickname(Snowflake userId, Snowflake guildId)
{
    if (!guildId.isValid())
        return relationshipManager ? relationshipManager->getNickname(userId) : QString();

    auto member = getMember(guildId, userId);
    return member ? member->nick.valueOr() : QString();
}

QString UserManager::getDisplayName(Snowflake userId, Snowflake guildId)
{
    auto user = getUser(userId);
    if (!user)
        return tr("Unknown User");

    QString nick = getNickname(userId, guildId);
    return nick.isEmpty() ? user->getDisplayName() : nick;
}

QString UserManager::getPrivateChannelName(const Discord::Channel &channel)
{
    if (channel.name.hasValue() && !channel.name->isEmpty())
        return channel.name.get();

    QStringList names;

    if (channel.recipients.hasValue()) {
        for (const auto &user : channel.recipients.get()) {
            QString friendNickname = getNickname(user.id.get(), Snowflake::Invalid);
            names.append(friendNickname.isEmpty() ? user.getDisplayName() : friendNickname);
        }
    } else if (channel.recipientIds.hasValue()) {
        for (const auto &userId : channel.recipientIds.get()) {
            if (getUser(userId))
                names.append(getDisplayName(userId));
        }
    }

    return names.isEmpty() ? "Unnamed" : names.join(", ");
}

QString UserManager::getAuthorDisplayName(const Discord::User &author, Snowflake guildId)
{
    Snowflake authorId = author.id.get();
    QString nick = getNickname(authorId, guildId);
    if (!nick.isEmpty())
        return nick;

    if (!author.bot.valueOr(false)) {
        if (auto cached = getUser(authorId))
            return cached->getDisplayName();
    }
    return author.getDisplayName();
}

QUrl UserManager::getAvatarUrl(const Discord::User &user, Snowflake guildId, int size)
{
    Snowflake userId = user.id.get();
    QString memberHash;
    if (guildId.isValid()) {
        if (auto member = getMember(guildId, userId))
            memberHash = member->avatar.valueOr();
    }
    return Discord::Cdn::effectiveAvatar(guildId, userId, memberHash, user.avatar.get(), size);
}

void UserManager::saveUser(const Discord::User &user)
{
    userCache.insert(user.id, new Discord::User(user));
    userRepo.saveUser(user);
}

void UserManager::saveUsers(const QList<Discord::User> &users)
{
    for (const auto &user : users)
        userCache.insert(user.id, new Discord::User(user));

    userRepo.saveUsers(users);
}

void UserManager::saveMember(Snowflake guildId, Snowflake userId, const Discord::Member &member)
{
    MemberKey key{ guildId, userId };

    memberCache.insert(key, new Discord::Member(member));
    memberRepo.saveMember(guildId, userId, member);
}

void UserManager::saveMembers(Snowflake guildId, const QList<Discord::Member> &members)
{
    for (const auto &member : members) {
        if (!member.user.hasValue() || !member.user->id.hasValue())
            continue;
        Snowflake userId = member.user->id.get();
        memberCache.insert(MemberKey{ guildId, userId }, new Discord::Member(member));
    }
    memberRepo.saveMembers(guildId, members);
}

void UserManager::removeGuildMembers(Snowflake guildId)
{
    const QList<MemberKey> keys = memberCache.keys();
    for (const MemberKey &key : keys)
        if (key.guildId == guildId)
            memberCache.remove(key);
}

void UserManager::saveMemberWithUser(Snowflake guildId, const Discord::Member &member)
{
    if (member.user.hasValue()) {
        saveUser(member.user.get());
        saveMember(guildId, member.user->id, member);
    }
}

void UserManager::removeMember(Snowflake guildId, Snowflake userId)
{
    memberCache.remove(MemberKey{ guildId, userId });
    memberRepo.deleteMember(guildId, userId);
}

void UserManager::loadNotesFromReady(const QHash<Snowflake, QString> &readyNotes)
{
    notes = readyNotes;
    qCInfo(LogCore) << "Loaded" << notes.size() << "user notes from READY";
}

void UserManager::setCachedNote(Snowflake userId, const QString &note)
{
    if (note.isEmpty())
        notes.remove(userId);
    else
        notes.insert(userId, note);
    emit noteChanged(userId);
}

std::optional<QString> UserManager::getCachedNote(Snowflake userId) const
{
    auto it = notes.constFind(userId);
    if (it == notes.constEnd())
        return std::nullopt;
    return it.value();
}

} // namespace Core
} // namespace Acheron
