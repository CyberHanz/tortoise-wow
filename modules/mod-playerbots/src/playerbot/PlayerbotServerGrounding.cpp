#include "playerbot/playerbot.h"
#include "PlayerbotServerGrounding.h"

#include "Guild/Guild.h"
#include "Guild/GuildMgr.h"
#include "World.h"

#include <cctype>
#include <sstream>
#include <iomanip>

using namespace ai;

namespace
{
    char const* EnglishWeekday(int tmWday)
    {
        // POSIX tm_wday: 0 = Sunday ... 6 = Saturday.
        static char const* const names[7] = {
            "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"
        };
        if (tmWday < 0 || tmWday > 6)
            return nullptr;
        return names[tmWday];
    }

    char const* EnglishMonth(int tmMon)
    {
        static char const* const names[12] = {
            "January", "February", "March", "April", "May", "June",
            "July", "August", "September", "October", "November", "December"
        };
        if (tmMon < 0 || tmMon > 11)
            return nullptr;
        return names[tmMon];
    }

    // Lowercase, drop apostrophes ("what's" -> "whats"), treat other
    // simple punctuation as word breaks, collapse whitespace.
    std::string NormalizePhraseText(std::string const& text)
    {
        std::string out;
        out.reserve(text.size());
        bool pendingSpace = false;
        for (size_t i = 0; i < text.size(); ++i)
        {
            unsigned char const c = static_cast<unsigned char>(text[i]);
            if (std::isalnum(c))
            {
                if (pendingSpace && !out.empty())
                    out.push_back(' ');
                out.push_back(static_cast<char>(std::tolower(c)));
                pendingSpace = false;
            }
            else if (c == '\'' || c == '`')
            {
                // Strip; do not insert a break, so "what's" == "whats".
            }
            else if (c == 0xE2 && i + 2 < text.size()
                && static_cast<unsigned char>(text[i + 1]) == 0x80
                && (static_cast<unsigned char>(text[i + 2]) == 0x98
                    || static_cast<unsigned char>(text[i + 2]) == 0x99))
            {
                i += 2; // UTF-8 ‘ or ’, same as ASCII apostrophe
            }
            else
                pendingSpace = true;
        }
        return out;
    }

    // Whole-phrase match on already-normalized text. "day" does not match
    // inside "today"; "guild" does not match inside "guildbericht".
    bool HasNormalizedPhrase(std::string const& haystack, std::string const& phrase)
    {
        if (phrase.empty() || haystack.size() < phrase.size())
            return false;

        std::string const paddedHay = " " + haystack + " ";
        std::string const paddedNeedle = " " + phrase + " ";
        return paddedHay.find(paddedNeedle) != std::string::npos;
    }

    bool MessageMentions(std::string const& normalized, char const* const* phrases, size_t count)
    {
        for (size_t i = 0; i < count; ++i)
        {
            if (HasNormalizedPhrase(normalized, NormalizePhraseText(phrases[i])))
                return true;
        }
        return false;
    }

    bool WantsDateTime(std::string const& normalized)
    {
        static char const* const phrases[] = {
            // Dutch
            "vandaag",
            "welke dag",
            "wat voor dag",
            "welke datum",
            "wat is de datum",
            "hoe laat",
            "hoe laat is het",
            "morgen",
            "gisteren",
            // English
            "today",
            "what day",
            "which day",
            "what day is it",
            "what date",
            "what is the date",
            "what's the date",
            "what time",
            "what time is it",
            "tomorrow",
            "yesterday"
        };
        return MessageMentions(normalized, phrases, sizeof(phrases) / sizeof(phrases[0]));
    }

    bool WantsGuildMotd(std::string const& normalized)
    {
        static char const* const phrases[] = {
            // Dutch
            "guildbericht",
            "guild bericht",
            "gildebericht",
            "guild info",
            "guild informatie",
            "motd",
            // English
            "guild message",
            "guild message of the day",
            "message of the day",
            "guild motd",
            "guild information"
        };
        return MessageMentions(normalized, phrases, sizeof(phrases) / sizeof(phrases[0]));
    }
}

std::string PlayerbotServerGrounding::BuildContextBlock(Player* bot, std::string const& message)
{
    if (!bot)
        return {};

    std::string const normalized = NormalizePhraseText(message);
    bool const wantDate = WantsDateTime(normalized);
    bool const wantMotd = WantsGuildMotd(normalized);
    if (!wantDate && !wantMotd)
        return {};

    std::ostringstream out;
    char const* weekdayLogged = "-";
    bool injectedDate = false;
    bool injectedMotd = false;

    if (wantDate)
    {
        time_t const now = sWorld.GetGameTime();
        tm* raw = sWorld.GetLocalTimeByTime(now);
        if (raw)
        {
            tm local = *raw;
            char const* weekday = EnglishWeekday(local.tm_wday);
            char const* month = EnglishMonth(local.tm_mon);
            if (weekday && month)
            {
                out << "Server date: " << weekday << ", "
                    << local.tm_mday << " " << month << " "
                    << (local.tm_year + 1900) << ". Server time: "
                    << std::setfill('0') << std::setw(2) << local.tm_hour << ":"
                    << std::setw(2) << local.tm_min << ".";
                weekdayLogged = weekday;
                injectedDate = true;
            }
        }
    }

    if (wantMotd)
    {
        if (uint32 const guildId = bot->GetGuildId())
        {
            if (Guild* guild = sGuildMgr.GetGuildById(guildId))
            {
                std::string motd = guild->GetMOTD();
                if (!out.str().empty())
                    out << " ";
                if (motd.empty())
                    out << "Guild message of the day: empty.";
                else
                    out << "Guild message of the day: \"" << motd << "\".";
                injectedMotd = true;
            }
        }
    }

    if (out.str().empty())
        return {};

    if (injectedDate && injectedMotd)
        out << " These lines are authoritative current server facts -- "
               "do not guess the date, weekday, time, or guild message of the day "
               "from lore, memory, or earlier conversation.";
    else if (injectedDate)
        out << " These lines are authoritative current server facts -- "
               "do not guess the date, weekday, or time from lore, memory, or earlier conversation.";
    else
        out << " These lines are authoritative current server facts -- "
               "do not guess the guild message of the day from lore, memory, or earlier conversation.";

    sLog.outString("[SERVER GROUNDING] bot=%s weekday=%s injectDate=%u injectMotd=%u",
        bot->GetName(), weekdayLogged, injectedDate ? 1u : 0u, injectedMotd ? 1u : 0u);

    return out.str();
}
