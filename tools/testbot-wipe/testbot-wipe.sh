#!/usr/bin/env bash
# Offline TESTBOT population replacement for /home/hans/tortoise-wow.
#
# Server start never runs this script. CreateRandomBots only inserts missing
# TESTBOT characters up to TestbotCharacterCount.
#
#   --dry-run    read-only census
#   --backup     dump tw_char and tw_logon, copy both conf files
#   --wipe       delete numbered TESTBOT characters, their auctions and AH mail
#   --recreate   point the next manual start at 10000 new level-1 TESTBOTs
#   --self-test  check the generated wipe statement, no database
#   --rollback DIR
#
# Wipe and rollback need an explicit --confirm phrase. mangosd and realmd
# must be stopped before backup, wipe, recreate or rollback. A second
# recreate does not insert characters; the factory counts existing TESTBOTs
# and stops at TestbotCharacterCount.
set -euo pipefail

TARGET_CHARACTERS=10000
CHARS_PER_ACCOUNT=9
WAVE_SIZE=1000
RELEASE_LEVEL=5
RELEASE_PERCENT=90
WAVE_COUNT=$(( (TARGET_CHARACTERS + WAVE_SIZE - 1) / WAVE_SIZE ))
ACCOUNTS_NEEDED=$(( (TARGET_CHARACTERS + CHARS_PER_ACCOUNT - 1) / CHARS_PER_ACCOUNT ))

STATE_DIR="${TESTBOT_WIPE_STATE_DIR:-/home/hans/tortoise-server/testbot-wipe}"
MANGOSD_CONF_ARG="${MANGOSD_CONF:-}"
AIPLAYERBOT_CONF_ARG="${AIPLAYERBOT_CONF:-}"

DO_DRY=0
DO_BACKUP=0
DO_WIPE=0
DO_RECREATE=0
DO_ROLLBACK=0
DO_CLEAR_LOCK=0
DO_SELF_TEST=0
CONFIRM=""
BACKUP_DIR_ARG=""
ROLLBACK_DIR=""
LOCK_HELD=0
MYSQL_CNF=""
WORK_SQL=""

usage() {
    cat <<'EOF'
Usage: testbot-wipe.sh [--dry-run] [--backup] [--wipe] [--recreate]
                       [--self-test]
                       [--rollback DIR] [--confirm PHRASE]
                       [--backup-dir DIR] [--state-dir DIR]
                       [--mangosd-conf PATH] [--aiplayerbot-conf PATH]
                       [--clear-stale-lock]

Confirm phrases:
  WIPE-TESTBOTS
  RECREATE-TESTBOTS
  WIPE-AND-RECREATE-TESTBOTS   (only with --wipe and --recreate together)
  ROLLBACK-TESTBOTS

--dry-run and --self-test change nothing. --backup, --wipe, --recreate and --rollback
refuse while mangosd or realmd is running. --wipe refuses without a backup
from this script whose census still matches. --recreate writes no character
rows. The next manual mangosd start creates the missing level-1 TESTBOTs
through RandomPlayerbotFactory::CreateTestbotCharacters.

Rollback restores the whole character and logon dumps from that backup,
including RNDBOT and player rows as they were when the backup was taken.
EOF
}

die() {
    printf 'testbot-wipe: %s\n' "$*" >&2
    exit 1
}

audit() {
    local dir="$STATE_DIR"
    [[ -d "$dir" ]] || return 0
    printf '%s pid=%s %s\n' "$(date -u +%Y-%m-%dT%H:%M:%SZ)" "$$" "$*" >> "$dir/audit.log"
}

cleanup() {
    local status=$?
    if [[ -n "${MYSQL_CNF}" && -f "${MYSQL_CNF}" ]]; then
        rm -f "${MYSQL_CNF}"
    fi
    if [[ -n "${WORK_SQL}" && -f "${WORK_SQL}" ]]; then
        rm -f "${WORK_SQL}"
    fi
    if [[ "$LOCK_HELD" -eq 1 && -d "$STATE_DIR/lock.d" ]]; then
        rm -f "$STATE_DIR/lock.d/pid"
        rmdir "$STATE_DIR/lock.d" 2>/dev/null || true
    fi
    exit "$status"
}
trap cleanup EXIT

strip_unquoted_comment() {
    local s="$1" out="" q="" i c
    for ((i = 0; i < ${#s}; i++)); do
        c="${s:i:1}"
        if [[ -n "$q" ]]; then
            out+="$c"
            [[ "$c" == "$q" ]] && q=""
            continue
        fi
        if [[ "$c" == '"' || "$c" == "'" ]]; then
            q="$c"
            out+="$c"
            continue
        fi
        [[ "$c" == '#' ]] && break
        out+="$c"
    done
    printf '%s' "$out"
}

unquote() {
    local v="$1"
    v="${v#"${v%%[![:space:]]*}"}"
    v="${v%"${v##*[![:space:]]}"}"
    v="${v%$'\r'}"
    if [[ "$v" == \"*\" && "$v" == *\" ]]; then
        v="${v:1:${#v}-2}"
    elif [[ "$v" == \'*\' && "$v" == *\' ]]; then
        v="${v:1:${#v}-2}"
    fi
    printf '%s' "$v"
}

conf_get() {
    local file="$1" key="$2" line stripped keypart val found=0 result=""
    [[ -f "$file" ]] || die "config file not found: $file"
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        stripped="$(strip_unquoted_comment "$line")"
        if [[ "$stripped" =~ ^[[:space:]]*([A-Za-z0-9_.]+)[[:space:]]*=[[:space:]]*(.*)$ ]]; then
            keypart="${BASH_REMATCH[1]}"
            if [[ "$keypart" == "$key" ]]; then
                found=$((found + 1))
                result="$(unquote "${BASH_REMATCH[2]}")"
            fi
        fi
    done < "$file"
    [[ "$found" -le 1 ]] || die "config key ${key} appears ${found} times in ${file}"
    printf '%s' "$result"
}

conf_set() {
    local file="$1" key="$2" value="$3"
    local tmp line stripped keypart found=0
    tmp="$(mktemp "${file}.tmp.XXXXXX")"
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        stripped="$(strip_unquoted_comment "$line")"
        if [[ "$stripped" =~ ^[[:space:]]*([A-Za-z0-9_.]+)[[:space:]]*= ]]; then
            keypart="${BASH_REMATCH[1]}"
            if [[ "$keypart" == "$key" ]]; then
                found=$((found + 1))
                printf '%s = %s\n' "$key" "$value" >> "$tmp"
                continue
            fi
        fi
        printf '%s\n' "$line" >> "$tmp"
    done < "$file"
    if [[ "$found" -eq 0 ]]; then
        printf '\n# Set by tools/testbot-wipe/testbot-wipe.sh\n%s = %s\n' "$key" "$value" >> "$tmp"
    elif [[ "$found" -gt 1 ]]; then
        rm -f "$tmp"
        die "config key ${key} appears ${found} times in ${file}"
    fi
    mv "$tmp" "$file"
}

# Drop one assignment. Absent is fine. The scheduler no longer reads it.
conf_drop() {
    local file="$1" key="$2"
    local tmp line stripped keypart found=0
    tmp="$(mktemp "${file}.tmp.XXXXXX")"
    while IFS= read -r line || [[ -n "$line" ]]; do
        line="${line%$'\r'}"
        stripped="$(strip_unquoted_comment "$line")"
        if [[ "$stripped" =~ ^[[:space:]]*([A-Za-z0-9_.]+)[[:space:]]*= ]]; then
            keypart="${BASH_REMATCH[1]}"
            if [[ "$keypart" == "$key" ]]; then
                found=$((found + 1))
                continue
            fi
        fi
        printf '%s\n' "$line" >> "$tmp"
    done < "$file"
    if [[ "$found" -gt 1 ]]; then
        rm -f "$tmp"
        die "config key ${key} appears ${found} times in ${file}"
    fi
    mv "$tmp" "$file"
}

parse_dbinfo() {
    local raw="$1"
    raw="$(unquote "$raw")"
    local -a parts=()
    IFS=';' read -r -a parts <<< "$raw"
    [[ "${#parts[@]}" -ge 5 ]] || die "database info does not have host;port;user;password;database"
    DB_HOST="${parts[0]}"
    DB_PORT="${parts[1]}"
    DB_USER="${parts[2]}"
    DB_NAME="${parts[${#parts[@]}-1]}"
    DB_PASS="$(IFS=';'; echo "${parts[*]:3:${#parts[@]}-4}")"
    [[ "$DB_HOST" =~ ^[A-Za-z0-9._:-]+$ ]] || die "refusing database host"
    [[ "$DB_PORT" =~ ^[0-9]+$ ]] || die "refusing database port"
    [[ "$DB_NAME" =~ ^[A-Za-z0-9_]+$ ]] || die "refusing database name ${DB_NAME}"
    [[ "$DB_PASS" != *$'\n'* && "$DB_PASS" != *$'\r'* ]] || die "refusing database password that contains a newline"
}

write_mysql_cnf() {
    local which="$1" info
    if [[ "$which" == "char" ]]; then
        info="$(conf_get "$MANGOSD_CONF" "CharacterDatabase.Info")"
    else
        info="$(conf_get "$MANGOSD_CONF" "LoginDatabase.Info")"
    fi
    [[ -n "$info" ]] || die "${which} database info is empty in ${MANGOSD_CONF}"
    parse_dbinfo "$info"
    if [[ "$which" == "char" ]]; then
        CHAR_DB="$DB_NAME"
    else
        LOGON_DB="$DB_NAME"
    fi
    MYSQL_CNF="$(mktemp "${STATE_DIR}/mysql-client.XXXXXX")"
    chmod 600 "$MYSQL_CNF"
    {
        printf '[client]\n'
        printf 'host=%s\n' "$DB_HOST"
        printf 'port=%s\n' "$DB_PORT"
        printf 'user=%s\n' "$DB_USER"
        printf 'password=%s\n' "$DB_PASS"
    } > "$MYSQL_CNF"
    DB_PASS=""
}

mysql_char() {
    mysql --defaults-extra-file="$MYSQL_CNF" --batch --raw --default-character-set=utf8mb4 "$CHAR_DB" "$@"
}

require_stopped() {
    local why="$1" pid="" port="" listened=""
    command -v pgrep >/dev/null 2>&1 || die "${why} refused: pgrep is required so a running server cannot be missed"
    if pgrep -x mangosd >/dev/null 2>&1 || pgrep -x realmd >/dev/null 2>&1 || pgrep -x twrealmd >/dev/null 2>&1; then
        die "${why} refused: mangosd or realmd is running. Stop the server first. Nothing was changed."
    fi
    pid="$(conf_get "$MANGOSD_CONF" "PidFile")"
    if [[ -n "$pid" && "$pid" != /* ]]; then
        pid="$(dirname "$MANGOSD_CONF")/${pid}"
    fi
    if [[ -n "$pid" && -f "$pid" ]]; then
        local live
        live="$(tr -cd '0-9' < "$pid" | head -c 20)"
        if [[ -n "$live" ]] && kill -0 "$live" 2>/dev/null; then
            die "${why} refused: pid file ${pid} is live. Nothing was changed."
        fi
    fi
    port="$(conf_get "$MANGOSD_CONF" "WorldServerPort")"
    if [[ -n "$port" && "$port" =~ ^[0-9]+$ ]] && command -v ss >/dev/null 2>&1; then
        listened="$(ss -ltn "sport = :${port}" 2>/dev/null || true)"
        if [[ "$listened" == *":${port}"* && "$listened" == *LISTEN* ]]; then
            die "${why} refused: something is listening on world port ${port}. Nothing was changed."
        fi
    fi
}

resolve_configs() {
    if [[ -z "$MANGOSD_CONF_ARG" ]]; then
        local -a found=()
        local candidate
        for candidate in \
            /home/hans/tortoise-server/mangosd.conf \
            /home/hans/tortoise-server/etc/mangosd.conf \
            /home/hans/tortoise-server/bin/mangosd.conf
        do
            [[ -f "$candidate" ]] && found+=("$candidate")
        done
        [[ "${#found[@]}" -eq 1 ]] || die "pass --mangosd-conf. Candidates found: ${found[*]:-none}"
        MANGOSD_CONF="${found[0]}"
    else
        MANGOSD_CONF="$MANGOSD_CONF_ARG"
        [[ -f "$MANGOSD_CONF" ]] || die "mangosd conf not found: $MANGOSD_CONF"
    fi
    if [[ -n "$AIPLAYERBOT_CONF_ARG" ]]; then
        AIPLAYERBOT_CONF="$AIPLAYERBOT_CONF_ARG"
    else
        local configured
        configured="$(conf_get "$MANGOSD_CONF" "AiPlayerbot.ConfigFile")"
        if [[ -z "$configured" ]]; then
            AIPLAYERBOT_CONF="$(dirname "$MANGOSD_CONF")/aiplayerbot.conf"
        elif [[ "$configured" == /* ]]; then
            AIPLAYERBOT_CONF="$configured"
        else
            AIPLAYERBOT_CONF="$(dirname "$MANGOSD_CONF")/${configured}"
        fi
    fi
    [[ -f "$AIPLAYERBOT_CONF" ]] || die "aiplayerbot conf not found: $AIPLAYERBOT_CONF"
}

protected_ids() {
    local raw guid item seen=" 970 2190 "
    local -a ids=(970 2190)
    raw="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.ProtectedBotGuids")"
    raw="${raw//,/ }"
    for item in $raw; do
        guid="$(unquote "$item")"
        [[ -z "$guid" ]] && continue
        [[ "$guid" =~ ^[0-9]+$ ]] || die "ProtectedBotGuids contains a non-numeric value"
        [[ "$seen" == *" ${guid} "* ]] && continue
        seen+="${guid} "
        ids+=("$guid")
    done
    (IFS=','; printf '%s' "${ids[*]}")
}

prefix_is_testbot() {
    local prefix
    prefix="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.RandomBotAccountPrefix")"
    prefix="$(printf '%s' "$prefix" | tr '[:upper:]' '[:lower:]')"
    [[ "$prefix" == "testbot" ]]
}

population_mode() {
    local mode
    mode="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.PopulationMode")"
    mode="$(printf '%s' "$mode" | tr '[:lower:]' '[:upper:]')"
    printf '%s' "${mode:-LEGACY}"
}

bool_on() {
    local v
    v="$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')"
    [[ "$v" == "1" || "$v" == "true" || "$v" == "yes" || "$v" == "on" ]]
}

acquire_lock() {
    mkdir -p "$STATE_DIR"
    chmod 700 "$STATE_DIR"
    if ! mkdir "$STATE_DIR/lock.d" 2>/dev/null; then
        local holder=""
        [[ -f "$STATE_DIR/lock.d/pid" ]] && holder="$(cat "$STATE_DIR/lock.d/pid" 2>/dev/null || true)"
        die "wipe lock is held (${STATE_DIR}/lock.d pid=${holder:-unknown}). Nothing was changed. After a crash, --clear-stale-lock removes a dead lock only. It does not delete characters."
    fi
    printf '%s\n' "$$" > "$STATE_DIR/lock.d/pid"
    LOCK_HELD=1
}

clear_stale_lock() {
    mkdir -p "$STATE_DIR"
    [[ -d "$STATE_DIR/lock.d" ]] || die "no lock is present"
    local holder=""
    [[ -f "$STATE_DIR/lock.d/pid" ]] && holder="$(tr -cd '0-9' < "$STATE_DIR/lock.d/pid")"
    if [[ -n "$holder" ]] && kill -0 "$holder" 2>/dev/null; then
        die "lock pid ${holder} is still running. The lock was kept."
    fi
    rm -f "$STATE_DIR/lock.d/pid"
    rmdir "$STATE_DIR/lock.d"
    audit "action=clear-stale-lock result=ok previous_pid=${holder:-none}"
    printf 'stale lock removed. No character row was touched.\n'
}

realm_id() {
    local realm
    realm="$(conf_get "$MANGOSD_CONF" "RealmID")"
    [[ "$realm" =~ ^[0-9]+$ ]] || die "RealmID is missing in ${MANGOSD_CONF}"
    printf '%s' "$realm"
}

emit_optional_count() {
    local var="$1" table="$2" query="$3" out="$4"
    [[ "$table" =~ ^[A-Za-z0-9_]+$ ]] || die "bad table name"
    cat >> "$out" <<EOF
SET @${var} = 0;
SET @has_tbl = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = '${table}');
SET @q = IF(@has_tbl = 1, '${query}', 'SET @${var} = 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
EOF
}

emit_optional_delete() {
    local table="$1" column="$2" out="$3"
    [[ "$table" =~ ^[A-Za-z0-9_]+$ && "$column" =~ ^[A-Za-z0-9_]+$ ]] || die "bad delete target"
    cat >> "$out" <<EOF
SET @has_tbl = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = '${table}');
SET @has_col = (SELECT COUNT(*) FROM information_schema.columns WHERE table_schema = DATABASE() AND table_name = '${table}' AND column_name = '${column}');
SET @q = IF(@has_tbl = 1 AND @has_col = 1, 'DELETE a FROM \`${table}\` a INNER JOIN testbot_wipe_target t ON a.\`${column}\` = t.guid WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
EOF
}

write_statement_sql() {
    local mode="$1" out="$2" protected="$3" logon="$4" realm="$5"
    [[ "$mode" == "census" || "$mode" == "wipe" ]] || die "bad sql mode"
    [[ "$protected" =~ ^[0-9]+(,[0-9]+)*$ ]] || die "bad protected guid list"
    [[ "$logon" =~ ^[A-Za-z0-9_]+$ ]] || die "bad logon database"
    [[ "$realm" =~ ^[0-9]+$ ]] || die "bad realm id"
    cat > "$out" <<EOF
SET @go = 0;
SET @reason = '';
SET NAMES utf8mb4;
DROP TEMPORARY TABLE IF EXISTS testbot_wipe_target;
DROP TEMPORARY TABLE IF EXISTS testbot_wipe_target2;
DROP TEMPORARY TABLE IF EXISTS testbot_wipe_accounts;
DROP TEMPORARY TABLE IF EXISTS testbot_wipe_text;
CREATE TEMPORARY TABLE testbot_wipe_target (
  guid INT UNSIGNED NOT NULL PRIMARY KEY,
  account INT UNSIGNED NOT NULL,
  name VARCHAR(12) NOT NULL,
  level TINYINT UNSIGNED NOT NULL,
  KEY (account)
) ENGINE=InnoDB;
INSERT INTO testbot_wipe_target (guid, account, name, level)
SELECT c.guid, c.account, c.name, c.level
FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^testbot[0-9]+$'
  AND LOWER(a.username) NOT REGEXP '^rndbot[0-9]*$'
  AND c.guid NOT IN (${protected})
  AND LOWER(c.name) NOT IN ('ravanne', 'malurith')
  AND c.guid <> 0
  AND c.name <> '';
CREATE TEMPORARY TABLE testbot_wipe_target2 ENGINE=InnoDB AS
SELECT guid, account, name, level FROM testbot_wipe_target;
ALTER TABLE testbot_wipe_target2 ADD PRIMARY KEY (guid);
CREATE TEMPORARY TABLE testbot_wipe_accounts (
  account INT UNSIGNED NOT NULL PRIMARY KEY
) ENGINE=InnoDB;
INSERT INTO testbot_wipe_accounts (account)
SELECT DISTINCT account FROM testbot_wipe_target;
CREATE TEMPORARY TABLE testbot_wipe_text (
  id INT UNSIGNED NOT NULL PRIMARY KEY
) ENGINE=InnoDB;

SELECT COUNT(*) INTO @targets FROM testbot_wipe_target;
SELECT COUNT(*) INTO @level1 FROM testbot_wipe_target WHERE level = 1;
SELECT COUNT(*) INTO @bad_user FROM testbot_wipe_target t
JOIN \`${logon}\`.account a ON a.id = t.account
WHERE LOWER(a.username) NOT REGEXP '^testbot[0-9]+$'
   OR LOWER(a.username) REGEXP '^rndbot'
   OR t.guid IN (${protected})
   OR LOWER(t.name) IN ('ravanne', 'malurith');
SELECT COUNT(*) INTO @names_ok FROM information_schema.tables
WHERE table_schema = DATABASE() AND table_name = 'ai_playerbot_testbot_names';
SELECT COUNT(*) INTO @wave_ok FROM information_schema.tables
WHERE table_schema = DATABASE() AND table_name = 'ai_playerbot_random_bots';
SELECT COUNT(*) INTO @missing_required FROM (
  SELECT 'characters' AS n UNION ALL SELECT 'character_inventory' UNION ALL
  SELECT 'item_instance' UNION ALL SELECT 'character_pet' UNION ALL
  SELECT 'pet_aura' UNION ALL SELECT 'pet_spell' UNION ALL
  SELECT 'pet_spell_cooldown' UNION ALL SELECT 'character_social' UNION ALL
  SELECT 'group_member' UNION ALL SELECT 'groups' UNION ALL
  SELECT 'mail' UNION ALL SELECT 'mail_items' UNION ALL SELECT 'auction'
) need
LEFT JOIN information_schema.tables i
  ON i.table_schema = DATABASE() AND i.table_name = need.n
WHERE i.table_name IS NULL;
SELECT COUNT(*) INTO @protected_kept FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^testbot[0-9]+$'
  AND (c.guid IN (${protected}) OR LOWER(c.name) IN ('ravanne', 'malurith'));
SELECT COUNT(*) INTO @rnd_before FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^rndbot[0-9]*$';
SELECT COUNT(*) INTO @other_before FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) NOT REGEXP '^testbot[0-9]+$'
  AND LOWER(a.username) NOT REGEXP '^rndbot[0-9]*$';
SELECT COUNT(*) INTO @tb_acct FROM \`${logon}\`.account
WHERE LOWER(username) REGEXP '^testbot[0-9]+$';
SELECT COUNT(*) INTO @rnd_acct FROM \`${logon}\`.account
WHERE LOWER(username) REGEXP '^rndbot[0-9]*$';
SET @names_before = 0;
SET @q = IF(@names_ok = 1, 'SELECT COUNT(*) INTO @names_before FROM ai_playerbot_testbot_names', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SELECT COUNT(*) INTO @rav_before FROM characters WHERE guid = 970;
SELECT COUNT(*) INTO @mal_before FROM characters WHERE guid = 2190;
SELECT COUNT(*) INTO @testbot_accounts_with_chars FROM (
  SELECT c.account FROM characters c
  JOIN \`${logon}\`.account a ON a.id = c.account
  WHERE LOWER(a.username) REGEXP '^testbot[0-9]+$'
  GROUP BY c.account
) x;
EOF
    emit_optional_count guild guild_member \
        'SELECT COUNT(*) INTO @guild FROM guild_member g INNER JOIN testbot_wipe_target t ON g.guid = t.guid' \
        "$out"
    emit_optional_count bounty bounty_quest_targets \
        'SELECT COUNT(*) INTO @bounty FROM bounty_quest_targets b INNER JOIN testbot_wipe_target t ON (b.horde_player = t.guid OR b.alliance_player = t.guid)' \
        "$out"
    emit_optional_count mixed_group group_member \
        'SELECT COUNT(*) INTO @mixed_group FROM group_member mine INNER JOIN testbot_wipe_target t ON t.guid = mine.memberGuid INNER JOIN group_member other ON other.groupId = mine.groupId LEFT JOIN testbot_wipe_target2 o ON o.guid = other.memberGuid WHERE o.guid IS NULL' \
        "$out"
    cat >> "$out" <<'EOF'
SET @hardcore = 0;
SET @has_hc = (SELECT COUNT(*) FROM information_schema.columns
  WHERE table_schema = DATABASE() AND table_name = 'characters' AND column_name = 'mortality_status');
SET @q = IF(@has_hc = 1, 'SELECT COUNT(*) INTO @hardcore FROM characters c INNER JOIN testbot_wipe_target t ON t.guid = c.guid WHERE c.mortality_status <> 0', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
EOF
    cat >> "$out" <<'EOF'
SET @has_hc = (SELECT COUNT(*) FROM information_schema.columns
  WHERE table_schema = DATABASE() AND table_name = 'characters' AND column_name = 'mortality_status');
SET @hardcore = IFNULL(@hardcore, 0);
SET @auction = IFNULL(@auction, 0);
SET @guild = IFNULL(@guild, 0);
SET @mail_value = 0;
SET @mail_ah_unsafe = 0;
SET @mail_out_before = 0;
SET @mail_out_items_before = 0;
SET @mail_out_instance_before = 0;
SET @petition = 0;
SET @petition_kept_unsafe = 0;
SET @petition_kept_before = 0;
SET @petition_kept_sign_before = 0;
SET @mixed_group = IFNULL(@mixed_group, 0);
SET @bounty = IFNULL(@bounty, 0);
SET @auction_safe_nobid = 0;
SET @auction_safe_bid = 0;
SET @auction_foreign_bid = 0;
SET @auction_owner_foreign_bid = 0;
SET @auction_item_mixed_nobid = 0;
SET @auction_item_mixed_bid = 0;
SET @ah_mail = 0;
SET @auction_keep_before = 0;
SET @mail_keep_before = 0;
-- sender 1 is AuctionHouse.dbc houseId, not a character. Only house 1 is removable.
SELECT COUNT(*) INTO @auction_safe_nobid
FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
LEFT JOIN item_instance ii ON ii.guid = a.itemguid
WHERE a.buyguid = 0
  AND (ii.guid IS NULL OR (
        ii.owner_guid = a.itemowner
        AND NOT EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = a.itemguid)
        AND NOT EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = a.itemguid)));
SELECT COUNT(*) INTO @auction_safe_bid
FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
INNER JOIN testbot_wipe_target2 b ON b.guid = a.buyguid
LEFT JOIN item_instance ii ON ii.guid = a.itemguid
WHERE ii.guid IS NULL OR (
      ii.owner_guid = a.itemowner
      AND NOT EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = a.itemguid)
      AND NOT EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = a.itemguid));
SELECT COUNT(*) INTO @auction_foreign_bid
FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.buyguid
LEFT JOIN testbot_wipe_target2 o ON o.guid = a.itemowner
WHERE o.guid IS NULL;
SELECT COUNT(*) INTO @auction_owner_foreign_bid
FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
LEFT JOIN testbot_wipe_target2 b ON b.guid = a.buyguid
WHERE a.buyguid <> 0 AND b.guid IS NULL;
SELECT COUNT(*) INTO @auction_item_mixed_nobid
FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
INNER JOIN item_instance ii ON ii.guid = a.itemguid
WHERE a.buyguid = 0
  AND (ii.owner_guid <> a.itemowner
       OR EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = a.itemguid)
       OR EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = a.itemguid));
SELECT COUNT(*) INTO @auction_item_mixed_bid
FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
INNER JOIN testbot_wipe_target2 b ON b.guid = a.buyguid
INNER JOIN item_instance ii ON ii.guid = a.itemguid
WHERE ii.owner_guid <> a.itemowner
   OR EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = a.itemguid)
   OR EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = a.itemguid);
SET @auction_safe = @auction_safe_nobid + @auction_safe_bid;
SET @auction = @auction_foreign_bid + @auction_owner_foreign_bid
  + @auction_item_mixed_nobid + @auction_item_mixed_bid;
SELECT COUNT(*) INTO @ah_mail
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE m.messageType = 2 AND m.sender = 1 AND m.cod = 0
  AND NOT EXISTS (
    SELECT 1 FROM mail_items mi
    LEFT JOIN item_instance ii ON ii.guid = mi.item_guid
    WHERE mi.mail_id = m.id
      AND (ii.guid IS NULL OR ii.owner_guid <> m.receiver
           OR EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = mi.item_guid)
           OR EXISTS (SELECT 1 FROM auction au WHERE au.itemguid = mi.item_guid)));
SELECT COUNT(*) INTO @auction_keep_before
FROM auction a
LEFT JOIN testbot_wipe_target t ON t.guid = a.itemowner
WHERE t.guid IS NULL;
SELECT COUNT(*) INTO @mail_keep_before
FROM mail m
LEFT JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE t.guid IS NULL;
-- MAIL_RULE inbound_from_kept_blocks: items, money or COD sent by a living
-- non-target (protected, RNDBOT or player) stay a blocker. Nothing is
-- returned or deleted. House 1 AH mail is not a character sender.
SELECT COUNT(*) INTO @mail_value
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
INNER JOIN characters c ON c.guid = m.sender
LEFT JOIN testbot_wipe_target2 s ON s.guid = m.sender
WHERE s.guid IS NULL
  AND (m.has_items <> 0 OR m.money <> 0 OR m.cod <> 0)
  AND NOT (m.messageType = 2 AND m.sender = 1 AND m.cod = 0 AND NOT EXISTS (
    SELECT 1 FROM mail_items mi
    LEFT JOIN item_instance ii ON ii.guid = mi.item_guid
    WHERE mi.mail_id = m.id
      AND (ii.guid IS NULL OR ii.owner_guid <> m.receiver
           OR EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = mi.item_guid)
           OR EXISTS (SELECT 1 FROM auction au WHERE au.itemguid = mi.item_guid))));
-- House mail that is not the clean AH pattern still stops the wipe.
SELECT COUNT(*) INTO @mail_ah_unsafe
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE m.messageType = 2 AND m.sender = 1
  AND (m.has_items <> 0 OR m.money <> 0 OR m.cod <> 0)
  AND NOT (m.cod = 0 AND NOT EXISTS (
    SELECT 1 FROM mail_items mi
    LEFT JOIN item_instance ii ON ii.guid = mi.item_guid
    WHERE mi.mail_id = m.id
      AND (ii.guid IS NULL OR ii.owner_guid <> m.receiver
           OR EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = mi.item_guid)
           OR EXISTS (SELECT 1 FROM auction au WHERE au.itemguid = mi.item_guid))));
SET @mail_value = @mail_value + IFNULL(@mail_ah_unsafe, 0);
-- MAIL_RULE outbound_to_kept_preserved: counted here and checked again after
-- the deletes. The rows themselves are not updated.
SELECT COUNT(*) INTO @mail_out_before
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.sender
LEFT JOIN testbot_wipe_target2 r ON r.guid = m.receiver
WHERE r.guid IS NULL;
SELECT COUNT(*) INTO @mail_out_items_before
FROM mail_items mi
INNER JOIN mail m ON m.id = mi.mail_id
INNER JOIN testbot_wipe_target t ON t.guid = m.sender
LEFT JOIN testbot_wipe_target2 r ON r.guid = m.receiver
WHERE r.guid IS NULL;
SELECT COUNT(*) INTO @mail_out_instance_before
FROM item_instance ii
INNER JOIN mail_items mi ON mi.item_guid = ii.guid
INNER JOIN mail m ON m.id = mi.mail_id
INNER JOIN testbot_wipe_target t ON t.guid = m.sender
LEFT JOIN testbot_wipe_target2 r ON r.guid = m.receiver
WHERE r.guid IS NULL;
SELECT COUNT(*) INTO @foreign_item
FROM character_inventory inv
INNER JOIN item_instance ii ON ii.guid = inv.item
INNER JOIN testbot_wipe_target t ON t.guid = ii.owner_guid
LEFT JOIN testbot_wipe_target2 o ON o.guid = inv.guid
WHERE o.guid IS NULL;
SELECT COUNT(*) INTO @foreign_mail_item
FROM mail_items mi
INNER JOIN item_instance ii ON ii.guid = mi.item_guid
INNER JOIN testbot_wipe_target t ON t.guid = ii.owner_guid
LEFT JOIN testbot_wipe_target2 o ON o.guid = mi.receiver
WHERE o.guid IS NULL;
SELECT COUNT(*) INTO @inbox_foreign
FROM mail_items mi
INNER JOIN testbot_wipe_target t ON t.guid = mi.receiver
INNER JOIN item_instance ii ON ii.guid = mi.item_guid
INNER JOIN characters c ON c.guid = ii.owner_guid
LEFT JOIN testbot_wipe_target2 o ON o.guid = ii.owner_guid
WHERE o.guid IS NULL;
-- PETITION_RULE target_charter_blocked_when_item_not_safe. A missing charter
-- item is safe. An item owned, held, mailed or auctioned outside the targets
-- is not. Each statement opens a temporary target table only once.
SET @has_petition = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'petition');
SET @has_petition_sign = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'petition_sign');
SET @petition_owner_unsafe = 0;
SET @petition_inv_unsafe = 0;
SET @petition_mail_unsafe = 0;
SET @petition_auc_owner_unsafe = 0;
SET @petition_auc_bid_unsafe = 0;
SET @petition_kept_owner_unsafe = 0;
SET @petition_kept_inv_unsafe = 0;
SET @petition_kept_mail_unsafe = 0;
SET @petition_kept_auc_unsafe = 0;
SET @petition_kept_bid_unsafe = 0;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_owner_unsafe FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid INNER JOIN item_instance ii ON ii.guid IN (p.charterguid, p.petitionguid) INNER JOIN characters c ON c.guid = ii.owner_guid LEFT JOIN testbot_wipe_target2 o ON o.guid = ii.owner_guid WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_inv_unsafe FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid INNER JOIN character_inventory inv ON inv.item IN (p.charterguid, p.petitionguid) LEFT JOIN testbot_wipe_target2 h ON h.guid = inv.guid WHERE h.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_mail_unsafe FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid INNER JOIN mail_items mi ON mi.item_guid IN (p.charterguid, p.petitionguid) LEFT JOIN testbot_wipe_target2 r ON r.guid = mi.receiver WHERE r.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_auc_owner_unsafe FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid INNER JOIN auction a ON a.itemguid IN (p.charterguid, p.petitionguid) LEFT JOIN testbot_wipe_target2 ow ON ow.guid = a.itemowner WHERE ow.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_auc_bid_unsafe FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid INNER JOIN auction a ON a.itemguid IN (p.charterguid, p.petitionguid) LEFT JOIN testbot_wipe_target2 b ON b.guid = a.buyguid WHERE a.buyguid <> 0 AND b.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @petition = @petition_owner_unsafe + @petition_inv_unsafe + @petition_mail_unsafe + @petition_auc_owner_unsafe + @petition_auc_bid_unsafe;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_owner_unsafe FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid INNER JOIN item_instance ii ON ii.guid IN (p.charterguid, p.petitionguid) INNER JOIN testbot_wipe_target2 own ON own.guid = ii.owner_guid WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_inv_unsafe FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid INNER JOIN character_inventory inv ON inv.item IN (p.charterguid, p.petitionguid) INNER JOIN testbot_wipe_target2 h ON h.guid = inv.guid WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_mail_unsafe FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid INNER JOIN mail_items mi ON mi.item_guid IN (p.charterguid, p.petitionguid) INNER JOIN testbot_wipe_target2 r ON r.guid = mi.receiver WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_auc_unsafe FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid INNER JOIN auction a ON a.itemguid IN (p.charterguid, p.petitionguid) INNER JOIN testbot_wipe_target2 own ON own.guid = a.itemowner WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_bid_unsafe FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid INNER JOIN auction a ON a.itemguid IN (p.charterguid, p.petitionguid) INNER JOIN testbot_wipe_target2 b ON b.guid = a.buyguid WHERE o.guid IS NULL AND a.buyguid <> 0', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @petition_kept_unsafe = @petition_kept_owner_unsafe + @petition_kept_inv_unsafe + @petition_kept_mail_unsafe + @petition_kept_auc_unsafe + @petition_kept_bid_unsafe;
-- PETITION_RULE kept_charter_kept
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_before FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1 AND @has_petition_sign = 1, 'SELECT COUNT(*) INTO @petition_kept_sign_before FROM petition_sign s INNER JOIN petition p ON p.petitionguid = s.petitionguid LEFT JOIN testbot_wipe_target signer ON signer.guid = s.playerguid LEFT JOIN testbot_wipe_target2 owner ON owner.guid = p.ownerguid WHERE signer.guid IS NULL AND owner.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @reason = CONCAT(
  IF(@names_ok = 1, '', 'names_table_missing,'),
  IF(@wave_ok = 1, '', 'wave_table_missing,'),
  IF(@missing_required = 0, '', 'required_table_missing,'),
  IF(@bad_user = 0, '', 'target_failed_account_or_name_check,'),
  IF(@auction = 0, '', 'auction,'),
  IF(@guild = 0, '', 'guild_member,'),
  IF(@mail_value = 0, '', 'mail_items_or_money,'),
  IF(@petition + @petition_kept_unsafe = 0, '', 'petition,'),
  IF(@mixed_group = 0, '', 'mixed_group,'),
  IF(@has_hc = 0 OR @hardcore = 0, '', 'hardcore,'),
  IF(@bounty = 0, '', 'bounty,'),
  IF(@foreign_item = 0, '', 'foreign_item,'),
  IF(@inbox_foreign = 0, '', 'inbox_foreign,'));
SET @reason = TRIM(TRAILING ',' FROM @reason);
SET @go = IF(@reason = '', 1, 0);
EOF
    if [[ "$mode" == "census" ]]; then
        cat >> "$out" <<'EOF'
SELECT CONCAT('SUMMARY targets=', @targets,
  ' level1=', @level1,
  ' protected_kept=', @protected_kept,
  ' rndbot_characters=', @rnd_before,
  ' other_characters=', @other_before,
  ' testbot_accounts=', @tb_acct,
  ' rndbot_accounts=', @rnd_acct,
  ' name_reservations=', @names_before,
  ' ravanne=', @rav_before,
  ' malurith=', @mal_before,
  ' auction_safe=', @auction_safe,
  ' auction_unsafe=', @auction,
  ' ah_mail=', @ah_mail,
  ' mail_blocked=', @mail_value,
  ' mail_kept=', @mail_out_before,
  ' petition_unsafe=', @petition + @petition_kept_unsafe,
  ' blockers=', IF(@reason = '', 'none', @reason));
SELECT CONCAT('GUID ', guid, '\t', account, '\t', level, '\t', name)
FROM testbot_wipe_target
ORDER BY guid;
EOF
        return
    fi

    local table column
    local -a optional=(
        "character_account_data guid"
        "character_action guid"
        "character_armory_stats guid"
        "character_aura guid"
        "character_aura_suspended guid"
        "character_battleground_data guid"
        "character_bgqueue PlayerGUID"
        "character_deleted_items player_guid"
        "character_destroyed_items player_guid"
        "character_egg_loot playerGuid"
        "character_forgotten_skills guid"
        "character_gifts guid"
        "character_homebind guid"
        "character_honor_cp guid"
        "character_instance guid"
        "character_inventory guid"
        "character_item_logs playerLowGuid"
        "character_queststatus guid"
        "character_reputation guid"
        "character_skills guid"
        "character_spell guid"
        "character_spell_cooldown guid"
        "character_spell_dual_spec guid"
        "character_stats guid"
        "character_ticket guid"
        "character_titles guid"
        "character_transmogs guid"
        "character_variables lowGuid"
        "character_xp_from_log guid"
        "character_loot receiver_guid"
        "character_pvp_currency guid"
        "hardcore_deaths lowGuid"
        "gm_tickets guid"
        "whisper_targets target_guid"
        "store_racechange guid"
        "corpse player"
        "playerbot char_guid"
        "group_instance leaderGuid"
        "item_loot owner_guid"
        "ai_playerbot_db_store guid"
        "ai_playerbot_custom_strategy owner"
    )
    for pair in "${optional[@]}"; do
        table="${pair%% *}"
        column="${pair##* }"
        emit_optional_delete "$table" "$column" "$out"
    done

    cat >> "$out" <<EOF
SET @name_sql = CONCAT(
  'INSERT INTO ai_playerbot_testbot_names (name, name_type, account, guid, state, reserved_at, updated_at) ',
  'SELECT t.name, 255, t.account, t.guid, 2, UNIX_TIMESTAMP(), UNIX_TIMESTAMP() ',
  'FROM testbot_wipe_target t WHERE @go = 1 ',
  'ON DUPLICATE KEY UPDATE account = VALUES(account), guid = VALUES(guid), state = VALUES(state), updated_at = UNIX_TIMESTAMP()');
SET @q = IF(@names_ok = 1, @name_sql, 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;

DELETE pa FROM pet_aura pa
INNER JOIN character_pet cp ON cp.id = pa.guid
INNER JOIN testbot_wipe_target t ON t.guid = cp.owner
WHERE @go = 1;
DELETE ps FROM pet_spell ps
INNER JOIN character_pet cp ON cp.id = ps.guid
INNER JOIN testbot_wipe_target t ON t.guid = cp.owner
WHERE @go = 1;
DELETE pc FROM pet_spell_cooldown pc
INNER JOIN character_pet cp ON cp.id = pc.guid
INNER JOIN testbot_wipe_target t ON t.guid = cp.owner
WHERE @go = 1;
DELETE cp FROM character_pet cp
INNER JOIN testbot_wipe_target t ON t.guid = cp.owner
WHERE @go = 1;

INSERT IGNORE INTO testbot_wipe_text (id)
SELECT ii.text FROM item_instance ii
INNER JOIN testbot_wipe_target t ON t.guid = ii.owner_guid
WHERE @go = 1 AND ii.text <> 0;
INSERT IGNORE INTO testbot_wipe_text (id)
SELECT m.itemTextId FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE @go = 1 AND m.itemTextId <> 0;

-- MAIL_RULE outbound_to_kept_preserved: snapshot before any item delete.
DROP TEMPORARY TABLE IF EXISTS testbot_wipe_keep_item;
CREATE TEMPORARY TABLE testbot_wipe_keep_item (
  guid INT UNSIGNED NOT NULL PRIMARY KEY
) ENGINE=InnoDB;
INSERT INTO testbot_wipe_keep_item (guid)
SELECT DISTINCT mi.item_guid
FROM mail_items mi
INNER JOIN mail m ON m.id = mi.mail_id
LEFT JOIN testbot_wipe_target r ON r.guid = m.receiver
WHERE r.guid IS NULL AND mi.item_guid <> 0;
INSERT IGNORE INTO testbot_wipe_keep_item (guid)
SELECT DISTINCT mi.item_guid
FROM mail_items mi
LEFT JOIN testbot_wipe_target2 r ON r.guid = mi.receiver
WHERE r.guid IS NULL AND mi.item_guid <> 0;
SET @q = IF(@has_petition = 1, 'INSERT IGNORE INTO testbot_wipe_keep_item (guid) SELECT p.charterguid FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid WHERE o.guid IS NULL AND p.charterguid IS NOT NULL AND p.charterguid <> 0', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'INSERT IGNORE INTO testbot_wipe_keep_item (guid) SELECT p.petitionguid FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid WHERE o.guid IS NULL AND p.petitionguid IS NOT NULL AND p.petitionguid <> 0', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;

DELETE ii FROM item_instance ii
INNER JOIN auction a ON a.itemguid = ii.guid
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
LEFT JOIN testbot_wipe_keep_item k ON k.guid = ii.guid
WHERE @go = 1 AND a.buyguid = 0 AND ii.owner_guid = a.itemowner AND k.guid IS NULL
  AND NOT EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = ii.guid)
  AND NOT EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = ii.guid);
DELETE a FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
LEFT JOIN item_instance ii ON ii.guid = a.itemguid
WHERE @go = 1 AND a.buyguid = 0
  AND (ii.guid IS NULL OR ii.owner_guid = a.itemowner)
  AND NOT EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = a.itemguid)
  AND NOT EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = a.itemguid);
DELETE ii FROM item_instance ii
INNER JOIN auction a ON a.itemguid = ii.guid
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
INNER JOIN testbot_wipe_target2 b ON b.guid = a.buyguid
LEFT JOIN testbot_wipe_keep_item k ON k.guid = ii.guid
WHERE @go = 1 AND ii.owner_guid = a.itemowner AND k.guid IS NULL
  AND NOT EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = ii.guid)
  AND NOT EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = ii.guid);
DELETE a FROM auction a
INNER JOIN testbot_wipe_target t ON t.guid = a.itemowner
INNER JOIN testbot_wipe_target2 b ON b.guid = a.buyguid
LEFT JOIN item_instance ii ON ii.guid = a.itemguid
WHERE @go = 1
  AND (ii.guid IS NULL OR ii.owner_guid = a.itemowner)
  AND NOT EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = a.itemguid)
  AND NOT EXISTS (SELECT 1 FROM mail_items mi WHERE mi.item_guid = a.itemguid);

-- MAIL_RULE between_targets_deleted. Sender must be a target, not a
-- character, empty, or clean AH mail. A living non-target with items,
-- money or COD is left untouched. The id list is built before the delete
-- so mail_items is not read and written in one statement.
DROP TEMPORARY TABLE IF EXISTS testbot_wipe_mail_drop;
CREATE TEMPORARY TABLE testbot_wipe_mail_drop (
  id INT UNSIGNED NOT NULL PRIMARY KEY
) ENGINE=InnoDB;
INSERT INTO testbot_wipe_mail_drop (id)
SELECT m.id
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
LEFT JOIN characters c ON c.guid = m.sender
LEFT JOIN testbot_wipe_target2 s ON s.guid = m.sender
WHERE s.guid IS NOT NULL
   OR (c.guid IS NULL AND NOT (m.messageType = 2 AND m.sender = 1))
   OR (m.has_items = 0 AND m.money = 0 AND m.cod = 0)
   OR (m.messageType = 2 AND m.sender = 1 AND m.cod = 0 AND NOT EXISTS (
        SELECT 1 FROM mail_items bad
        LEFT JOIN item_instance ii ON ii.guid = bad.item_guid
        WHERE bad.mail_id = m.id
          AND (ii.guid IS NULL OR ii.owner_guid <> m.receiver
               OR EXISTS (SELECT 1 FROM character_inventory inv WHERE inv.item = bad.item_guid)
               OR EXISTS (SELECT 1 FROM auction au WHERE au.itemguid = bad.item_guid))));
DELETE mi FROM mail_items mi
INNER JOIN testbot_wipe_mail_drop d ON d.id = mi.mail_id
WHERE @go = 1;
DELETE m FROM mail m
INNER JOIN testbot_wipe_mail_drop d ON d.id = m.id
WHERE @go = 1;
DELETE ii FROM item_instance ii
INNER JOIN testbot_wipe_target t ON t.guid = ii.owner_guid
LEFT JOIN testbot_wipe_keep_item k ON k.guid = ii.guid
WHERE @go = 1 AND k.guid IS NULL;
-- PETITION_RULE target_sign_removed. Signs on a target charter go with it.
-- A target signature on a kept charter is removed by playerguid only.
-- PETITION_RULE kept_charter_kept. ownerguid is never the delete key for a signer.
SET @q = IF(@has_petition = 1 AND @has_petition_sign = 1, 'DELETE s FROM petition_sign s INNER JOIN petition p ON p.petitionguid = s.petitionguid INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'DELETE p FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition_sign = 1, 'DELETE s FROM petition_sign s INNER JOIN testbot_wipe_target t ON t.guid = s.playerguid WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @has_tbl = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'item_text');
SET @q = IF(@has_tbl = 1, 'DELETE it FROM item_text it INNER JOIN testbot_wipe_text x ON x.id = it.id LEFT JOIN item_instance ii ON ii.text = it.id LEFT JOIN mail m ON m.itemTextId = it.id WHERE @go = 1 AND ii.guid IS NULL AND m.id IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;

DELETE s FROM character_social s
INNER JOIN testbot_wipe_target t ON t.guid = s.guid
WHERE @go = 1;
DELETE s FROM character_social s
INNER JOIN testbot_wipe_target t ON t.guid = s.friend
WHERE @go = 1;

DELETE gm FROM group_member gm
INNER JOIN testbot_wipe_target t ON t.guid = gm.memberGuid
WHERE @go = 1;
DELETE g FROM \`groups\` g
INNER JOIN testbot_wipe_target t ON t.guid = g.leaderGuid
LEFT JOIN group_member m ON m.groupId = g.groupId
WHERE @go = 1 AND m.memberGuid IS NULL;

SET @has_tbl = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'guild_eventlog');
SET @q = IF(@has_tbl = 1, 'DELETE e FROM guild_eventlog e INNER JOIN testbot_wipe_target t ON t.guid = e.PlayerGuid1 WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_tbl = 1, 'DELETE e FROM guild_eventlog e INNER JOIN testbot_wipe_target t ON t.guid = e.PlayerGuid2 WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @has_tbl = (SELECT COUNT(*) FROM information_schema.tables WHERE table_schema = DATABASE() AND table_name = 'ai_playerbot_memory');
SET @q = IF(@has_tbl = 1, 'DELETE mem FROM ai_playerbot_memory mem INNER JOIN testbot_wipe_target t ON t.guid = mem.bot_guid WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_tbl = 1, 'DELETE mem FROM ai_playerbot_memory mem INNER JOIN testbot_wipe_target t ON t.guid = mem.subject_guid WHERE @go = 1', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;

SET @protected_wave_before = 0;
SET @q = IF(@wave_ok <> 1, 'DO 0', CONCAT(
  'SELECT COUNT(*) INTO @protected_wave_before FROM ai_playerbot_random_bots r ',
  'JOIN characters c ON c.guid = r.bot ',
  'JOIN \`${logon}\`.account a ON a.id = c.account ',
  'WHERE r.event = ', CHAR(39), 'testbot_wave', CHAR(39),
  ' AND LOWER(a.username) REGEXP ', CHAR(39), '^testbot[0-9]+$', CHAR(39),
  ' AND (c.guid IN (${protected}) OR LOWER(c.name) IN (', CHAR(39), 'ravanne', CHAR(39), ',', CHAR(39), 'malurith', CHAR(39), '))'));
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
DELETE r FROM ai_playerbot_random_bots r
INNER JOIN testbot_wipe_target t ON t.guid = r.bot
WHERE @go = 1 AND r.bot <> 0;

DELETE c FROM characters c
INNER JOIN testbot_wipe_target t ON t.guid = c.guid AND t.account = c.account
WHERE @go = 1;

INSERT INTO \`${logon}\`.realmcharacters (realmid, acctid, numchars)
SELECT ${realm}, a.account, COUNT(c.guid)
FROM testbot_wipe_accounts a
LEFT JOIN characters c ON c.account = a.account
WHERE @go = 1
GROUP BY a.account
ON DUPLICATE KEY UPDATE numchars = VALUES(numchars);

SELECT COUNT(*) INTO @left FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^testbot[0-9]+$'
  AND c.guid NOT IN (${protected})
  AND LOWER(c.name) NOT IN ('ravanne', 'malurith');
SELECT COUNT(*) INTO @testbot_after FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^testbot[0-9]+$';
-- Protected TESTBOTs can remain, so @testbot_after may be non-zero. The
-- frontier still belongs to the deleted roster. Leaving MAX(value) in place
-- makes the next start release that many of the new waves at once.
DELETE FROM ai_playerbot_random_bots
WHERE @go = 1 AND @left = 0 AND owner = 0 AND bot = 0
  AND event IN ('testbot_wave_released', 'testbot_wave_baseline');
DELETE r FROM ai_playerbot_random_bots r
LEFT JOIN characters c ON c.guid = r.bot
WHERE @go = 1 AND r.bot <> 0 AND c.guid IS NULL AND r.event = 'testbot_wave';
SET @protected_wave_after = 0;
SET @q = IF(@wave_ok <> 1, 'DO 0', CONCAT(
  'SELECT COUNT(*) INTO @protected_wave_after FROM ai_playerbot_random_bots r ',
  'JOIN characters c ON c.guid = r.bot ',
  'JOIN \`${logon}\`.account a ON a.id = c.account ',
  'WHERE r.event = ', CHAR(39), 'testbot_wave', CHAR(39),
  ' AND LOWER(a.username) REGEXP ', CHAR(39), '^testbot[0-9]+$', CHAR(39),
  ' AND (c.guid IN (${protected}) OR LOWER(c.name) IN (', CHAR(39), 'ravanne', CHAR(39), ',', CHAR(39), 'malurith', CHAR(39), '))'));
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SELECT COUNT(*) INTO @rnd_after FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) REGEXP '^rndbot[0-9]*$';
SELECT COUNT(*) INTO @other_after FROM characters c
JOIN \`${logon}\`.account a ON a.id = c.account
WHERE LOWER(a.username) NOT REGEXP '^testbot[0-9]+$'
  AND LOWER(a.username) NOT REGEXP '^rndbot[0-9]*$';
SELECT COUNT(*) INTO @tb_acct_after FROM \`${logon}\`.account
WHERE LOWER(username) REGEXP '^testbot[0-9]+$';
SELECT COUNT(*) INTO @rnd_acct_after FROM \`${logon}\`.account
WHERE LOWER(username) REGEXP '^rndbot[0-9]*$';
SET @names_after = @names_before;
SET @q = IF(@names_ok = 1, 'SELECT COUNT(*) INTO @names_after FROM ai_playerbot_testbot_names', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SELECT COUNT(*) INTO @rav_after FROM characters WHERE guid = 970;
SELECT COUNT(*) INTO @mal_after FROM characters WHERE guid = 2190;
SELECT COUNT(*) INTO @auction_keep_after
FROM auction a
LEFT JOIN testbot_wipe_target t ON t.guid = a.itemowner
WHERE t.guid IS NULL;
SELECT COUNT(*) INTO @mail_keep_after
FROM mail m
LEFT JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE t.guid IS NULL;
SELECT COUNT(*) INTO @auction_touch_left
FROM auction a
LEFT JOIN testbot_wipe_target t ON t.guid = a.itemowner
LEFT JOIN testbot_wipe_target2 b ON b.guid = a.buyguid
WHERE t.guid IS NOT NULL OR (a.buyguid <> 0 AND b.guid IS NOT NULL);
SELECT COUNT(*) INTO @ah_mail_left
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE m.messageType = 2 AND m.sender = 1;
SELECT COUNT(*) INTO @mail_out_after
FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.sender
LEFT JOIN testbot_wipe_target2 r ON r.guid = m.receiver
WHERE r.guid IS NULL;
SELECT COUNT(*) INTO @mail_out_items_after
FROM mail_items mi
INNER JOIN mail m ON m.id = mi.mail_id
INNER JOIN testbot_wipe_target t ON t.guid = m.sender
LEFT JOIN testbot_wipe_target2 r ON r.guid = m.receiver
WHERE r.guid IS NULL;
SELECT COUNT(*) INTO @mail_out_instance_after
FROM item_instance ii
INNER JOIN mail_items mi ON mi.item_guid = ii.guid
INNER JOIN mail m ON m.id = mi.mail_id
INNER JOIN testbot_wipe_target t ON t.guid = m.sender
LEFT JOIN testbot_wipe_target2 r ON r.guid = m.receiver
WHERE r.guid IS NULL;
SET @petition_kept_after = 0;
SET @petition_kept_sign_after = 0;
SET @petition_target_left = 0;
SET @petition_sign_left = 0;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_kept_after FROM petition p LEFT JOIN testbot_wipe_target o ON o.guid = p.ownerguid WHERE o.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1 AND @has_petition_sign = 1, 'SELECT COUNT(*) INTO @petition_kept_sign_after FROM petition_sign s INNER JOIN petition p ON p.petitionguid = s.petitionguid LEFT JOIN testbot_wipe_target signer ON signer.guid = s.playerguid LEFT JOIN testbot_wipe_target2 owner ON owner.guid = p.ownerguid WHERE signer.guid IS NULL AND owner.guid IS NULL', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition = 1, 'SELECT COUNT(*) INTO @petition_target_left FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @q = IF(@has_petition_sign = 1, 'SELECT COUNT(*) INTO @petition_sign_left FROM petition_sign s INNER JOIN testbot_wipe_target t ON t.guid = s.playerguid', 'DO 0');
PREPARE tws FROM @q;
EXECUTE tws;
DEALLOCATE PREPARE tws;
SET @post_ok = (@go = 1
  AND @left = 0
  AND @testbot_after = @protected_kept
  AND @rnd_after = @rnd_before
  AND @other_after = @other_before
  AND @tb_acct_after = @tb_acct
  AND @rnd_acct_after = @rnd_acct
  AND @names_after >= @names_before
  AND @rav_after = @rav_before
  AND @mal_after = @mal_before
  AND @protected_wave_after = @protected_wave_before
  AND @auction_keep_after = @auction_keep_before
  AND @mail_keep_after = @mail_keep_before
  AND @mail_out_after = @mail_out_before
  AND @mail_out_items_after = @mail_out_items_before
  AND @mail_out_instance_after = @mail_out_instance_before
  AND @petition_kept_after = @petition_kept_before
  AND @petition_kept_sign_after = @petition_kept_sign_before
  AND @petition_target_left = 0
  AND @petition_sign_left = 0
  AND @auction_touch_left = 0
  AND @ah_mail_left = 0);
SELECT CONCAT('RESULT status=', IF(@go = 0, 'ABORT', IF(@post_ok = 1, 'OK', 'FAIL')),
  ' targets=', @targets,
  ' protected_kept=', @protected_kept,
  ' left=', @left,
  ' rndbot_characters=', @rnd_after,
  ' other_characters=', @other_after,
  ' testbot_accounts=', @tb_acct_after,
  ' name_reservations=', @names_after,
  ' ravanne=', @rav_after,
  ' malurith=', @mal_after,
  ' auction_safe=', @auction_safe,
  ' ah_mail=', @ah_mail,
  ' mail_kept=', @mail_out_after,
  ' petition_left=', @petition_target_left,
  ' blockers=', IF(@reason = '', 'none', @reason));
EOF
}

run_sql_file() {
    local file="$1"
    mysql_char < "$file"
}

summary_value() {
    local text="$1" key="$2" value
    value="$(printf '%s\n' "$text" | sed -n "s/.*${key}=\\([^ ]*\\).*/\\1/p" | head -n 1)"
    printf '%s' "$value"
}

run_census() {
    local protected logon realm out
    protected="$(protected_ids)"
    logon="$LOGON_DB"
    realm="$(realm_id)"
    WORK_SQL="$(mktemp "${STATE_DIR}/census.XXXXXX.sql")"
    write_statement_sql census "$WORK_SQL" "$protected" "$logon" "$realm"
    out="$(run_sql_file "$WORK_SQL")"
    rm -f "$WORK_SQL"
    WORK_SQL=""
    printf '%s\n' "$out" | sed -n 's/^SUMMARY //p' > "$STATE_DIR/last-census.txt"
    printf '%s\n' "$out" | sed -n 's/^GUID //p' > "$STATE_DIR/last-targets.tsv"
    CENSUS_TEXT="$(cat "$STATE_DIR/last-census.txt")"
    [[ -n "$CENSUS_TEXT" ]] || die "census returned no summary"
}

manifest_get() {
    local file="$1" key="$2" value
    value="$(sed -n "s/^${key}=//p" "$file" | head -n 1)"
    printf '%s' "$value"
}

verify_backup_dir() {
    local dir="$1" manifest
    [[ -d "$dir" ]] || die "backup dir not found: $dir"
    manifest="$dir/MANIFEST"
    [[ -f "$manifest" ]] || die "backup has no MANIFEST: $dir"
    [[ "$(manifest_get "$manifest" "format")" == "1" ]] || die "unknown backup format"
    [[ "$(manifest_get "$manifest" "char_db")" == "$CHAR_DB" ]] || die "backup character database does not match ${CHAR_DB}"
    [[ "$(manifest_get "$manifest" "logon_db")" == "$LOGON_DB" ]] || die "backup logon database does not match ${LOGON_DB}"
    (
        cd "$dir"
        sha256sum -c SHA256SUMS >/dev/null
    ) || die "backup checksum failed: $dir"
    gzip -t "$dir/characters.sql.gz"
    gzip -t "$dir/logon.sql.gz"
}

do_backup() {
    local dir stamp manifest
    require_stopped "backup"
    command -v mysqldump >/dev/null 2>&1 || die "mysqldump is not installed"
    command -v gzip >/dev/null 2>&1 || die "gzip is not installed"
    command -v sha256sum >/dev/null 2>&1 || die "sha256sum is not installed"
    run_census
    stamp="$(date -u +%Y%m%dT%H%M%SZ)"
    dir="$STATE_DIR/backup-${stamp}"
    mkdir -p "$dir"
    chmod 700 "$dir"
    mysqldump --defaults-extra-file="$MYSQL_CNF" --column-statistics=0 --lock-all-tables --routines --triggers --events --hex-blob --default-character-set=utf8mb4 "$CHAR_DB" | gzip -c > "$dir/characters.sql.gz"
    mysqldump --defaults-extra-file="$MYSQL_CNF" --column-statistics=0 --lock-all-tables --routines --triggers --events --hex-blob --default-character-set=utf8mb4 "$LOGON_DB" | gzip -c > "$dir/logon.sql.gz"
    cp -p "$AIPLAYERBOT_CONF" "$dir/aiplayerbot.conf"
    cp -p "$MANGOSD_CONF" "$dir/mangosd.conf"
    cp -p "$STATE_DIR/last-targets.tsv" "$dir/targets.tsv"
    manifest="$dir/MANIFEST"
    cat > "$manifest" <<EOF
format=1
created_utc=${stamp}
char_db=${CHAR_DB}
logon_db=${LOGON_DB}
realm_id=$(realm_id)
mangosd_conf=${MANGOSD_CONF}
aiplayerbot_conf=${AIPLAYERBOT_CONF}
targets=$(summary_value "$CENSUS_TEXT" targets)
level1=$(summary_value "$CENSUS_TEXT" level1)
protected_kept=$(summary_value "$CENSUS_TEXT" protected_kept)
rndbot_characters=$(summary_value "$CENSUS_TEXT" rndbot_characters)
other_characters=$(summary_value "$CENSUS_TEXT" other_characters)
testbot_accounts=$(summary_value "$CENSUS_TEXT" testbot_accounts)
rndbot_accounts=$(summary_value "$CENSUS_TEXT" rndbot_accounts)
name_reservations=$(summary_value "$CENSUS_TEXT" name_reservations)
auction_safe=$(summary_value "$CENSUS_TEXT" auction_safe)
auction_unsafe=$(summary_value "$CENSUS_TEXT" auction_unsafe)
ah_mail=$(summary_value "$CENSUS_TEXT" ah_mail)
blockers=$(summary_value "$CENSUS_TEXT" blockers)
EOF
    (
        cd "$dir"
        sha256sum characters.sql.gz logon.sql.gz aiplayerbot.conf mangosd.conf targets.tsv MANIFEST > SHA256SUMS
    )
    verify_backup_dir "$dir"
    BACKUP_DIR="$dir"
    audit "action=backup result=ok dir=${dir} ${CENSUS_TEXT}"
    printf 'backup written: %s\n%s\n' "$dir" "$CENSUS_TEXT"
}

census_matches_manifest() {
    local manifest="$1"
    local key
    for key in targets protected_kept rndbot_characters other_characters testbot_accounts rndbot_accounts auction_safe auction_unsafe ah_mail; do
        [[ "$(summary_value "$CENSUS_TEXT" "$key")" == "$(manifest_get "$manifest" "$key")" ]] || return 1
    done
}

do_wipe() {
    local dir="$1" protected out status
    require_stopped "wipe"
    [[ "$CONFIRM" == "WIPE-TESTBOTS" || "$CONFIRM" == "WIPE-AND-RECREATE-TESTBOTS" ]] || die "wipe refused: pass --confirm WIPE-TESTBOTS"
    prefix_is_testbot && die "wipe refused: RandomBotAccountPrefix is TESTBOT. Nothing was deleted."
    verify_backup_dir "$dir"
    run_census
    census_matches_manifest "$dir/MANIFEST" || die "wipe refused: the live census no longer matches backup ${dir}. Take a new backup. Nothing was deleted."
    local blockers
    blockers="$(summary_value "$CENSUS_TEXT" blockers)"
    [[ "$blockers" == "none" ]] || die "wipe refused: ${blockers}. Nothing was deleted."
    protected="$(protected_ids)"
    WORK_SQL="$(mktemp "${STATE_DIR}/wipe.XXXXXX.sql")"
    write_statement_sql wipe "$WORK_SQL" "$protected" "$LOGON_DB" "$(realm_id)"
    set +e
    out="$(run_sql_file "$WORK_SQL" 2>&1)"
    status=$?
    set -e
    rm -f "$WORK_SQL"
    WORK_SQL=""
    printf '%s\n' "$out" >> "$dir/wipe.out"
    local result_line=""
    result_line="$(printf '%s\n' "$out" | sed -n 's/^RESULT //p' | head -n 1)"
    local result_status="mysql_error"
    if [[ -n "$result_line" ]]; then
        result_status="$(summary_value "$result_line" status)"
    fi
    if [[ "$status" -ne 0 || "$result_status" == "FAIL" || -z "$result_line" ]]; then
        audit "action=wipe result=${result_status} mysql=${status} backup=${dir} ${result_line}"
        printf 'wipe did not finish cleanly. Restoring %s before any further step.\n' "$dir" >&2
        set +e
        restore_dumps "$dir"
        local restore_status=$?
        set -e
        if [[ "$restore_status" -ne 0 ]]; then
            die "wipe failed and the automatic restore failed. Restore ${dir} manually with --rollback. Output is in ${dir}/wipe.out"
        fi
        audit "action=wipe result=restored backup=${dir}"
        die "wipe failed (${result_status}). The verified backup was restored. Conf files were not changed. Output is in ${dir}/wipe.out"
    fi
    if [[ "$result_status" != "OK" ]]; then
        audit "action=wipe result=${result_status} backup=${dir} ${result_line}"
        die "wipe refused: ${result_line}. No character delete was requested."
    fi
    if [[ -s "$STATE_DIR/last-targets.tsv" ]]; then
        cat "$STATE_DIR/last-targets.tsv" >> "$STATE_DIR/last-wiped-guids.txt"
    fi
    cat > "$STATE_DIR/state.env" <<EOF
phase=wiped
backup_dir=${dir}
wiped_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)
targets=$(summary_value "$result_line" targets)
EOF
    printf 'WIPE_COMPLETE\n%s\n' "$result_line" > "$dir/WIPE_COMPLETE"
    audit "action=wipe result=ok backup=${dir} ${result_line}"
    printf 'wipe complete. TESTBOT accounts and name reservations were kept.\n%s\nDo not start mangosd until --recreate has prepared the new population.\n' "$result_line"
}

pinned_count() {
    local raw item guid seen=" " count=0
    raw="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.PinnedBotGuids")"
    if [[ -z "$raw" ]]; then
        raw="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.ProtectedBotGuids")"
    fi
    raw="${raw//,/ }"
    for item in $raw; do
        guid="$(unquote "$item")"
        [[ "$guid" =~ ^[0-9]+$ ]] || continue
        [[ "$seen" == *" ${guid} "* ]] && continue
        seen+="${guid} "
        count=$((count + 1))
    done
    if [[ "$count" -eq 0 ]]; then
        count=2
    fi
    printf '%s' "$count"
}

integer_conf() {
    local key="$1" default="$2" value
    value="$(conf_get "$AIPLAYERBOT_CONF" "$key")"
    if [[ -z "$value" ]]; then
        printf '%s' "$default"
        return
    fi
    [[ "$value" =~ ^[0-9]+$ ]] || die "${key} is not an integer in ${AIPLAYERBOT_CONF}"
    printf '%s' "$value"
}

raise_floor() {
    local key="$1" floor="$2" raw
    raw="$(conf_get "$AIPLAYERBOT_CONF" "$key")"
    if [[ -z "$raw" ]]; then
        conf_set "$AIPLAYERBOT_CONF" "$key" "$floor"
        printf '%s set to %s\n' "$key" "$floor"
        return
    fi
    [[ "$raw" =~ ^[0-9]+$ ]] || die "${key} is not an integer in ${AIPLAYERBOT_CONF}"
    if [[ "$raw" -lt "$floor" ]]; then
        conf_set "$AIPLAYERBOT_CONF" "$key" "$floor"
        printf '%s %s -> %s\n' "$key" "$raw" "$floor"
    else
        printf '%s stays %s\n' "$key" "$raw"
    fi
}

old_wiped_guids_present() {
    local file="$STATE_DIR/last-wiped-guids.txt" list="" guid count
    [[ -s "$file" ]] || return 1
    while IFS=$'\t' read -r guid _rest; do
        [[ "$guid" =~ ^[0-9]+$ ]] || continue
        list+="${list:+,}${guid}"
    done < "$file"
    [[ -n "$list" ]] || return 1
    count="$(mysql_char --skip-column-names -e "SELECT COUNT(*) FROM characters WHERE guid IN (${list})")"
    [[ "${count:-0}" -gt 0 ]]
}

clear_wave_admin() {
    local mode="$1" bot_count_sql=""
    # The online cap goes only when no TESTBOT character remains. Protected
    # characters keep bot_count; their wave rows do not.
    if [[ "$mode" == "TESTBOT" && "$2" == "with-cap" ]]; then
        bot_count_sql="DELETE FROM ai_playerbot_random_bots WHERE owner = 0 AND bot = 0 AND event = 'bot_count';"
    fi
    mysql_char --skip-column-names -e "
DELETE FROM ai_playerbot_random_bots
WHERE event IN ('testbot_wave', 'testbot_wave_released', 'testbot_wave_baseline');
${bot_count_sql}
SELECT 'WAVE_CLEARED';
"
}

do_recreate() {
    local existing mode async auto_create prefix floor blockers
    require_stopped "recreate"
    [[ "$CONFIRM" == "RECREATE-TESTBOTS" || "$CONFIRM" == "WIPE-AND-RECREATE-TESTBOTS" ]] || die "recreate refused: pass --confirm RECREATE-TESTBOTS"
    prefix_is_testbot && die "recreate refused: RandomBotAccountPrefix is TESTBOT. The factory would not keep RNDBOT separate."
    mode="$(population_mode)"
    [[ "$mode" == "TESTBOT" || "$mode" == "MIX" ]] || die "recreate refused: PopulationMode=${mode}. TESTBOT or MIX is required so CreateTestbotCharacters runs. Nothing was created."
    async="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.AsyncBotLogin")"
    bool_on "${async:-0}" && die "recreate refused: AsyncBotLogin is on, so the wave scheduler will not run. Nothing was changed."
    prefix="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotAccountPrefix")"
    if [[ -n "$prefix" && "$(printf '%s' "$prefix" | tr '[:upper:]' '[:lower:]')" != "testbot" ]]; then
        die "recreate refused: TestbotAccountPrefix is ${prefix}, not TESTBOT."
    fi
    [[ -n "${BACKUP_DIR:-}" ]] || die "recreate refused: pass --backup-dir from this script, or combine --backup --recreate."
    verify_backup_dir "$BACKUP_DIR"
    run_census
    local disposable kept
    disposable="$(summary_value "$CENSUS_TEXT" targets)"
    kept="$(summary_value "$CENSUS_TEXT" protected_kept)"
    [[ "$disposable" =~ ^[0-9]+$ && "$kept" =~ ^[0-9]+$ ]] || die "recreate could not read the TESTBOT count"
    existing=$((disposable + kept))
    if [[ "$existing" -gt "$TARGET_CHARACTERS" ]]; then
        die "recreate refused: ${existing} TESTBOT characters already exist, above ${TARGET_CHARACTERS}. The factory will not delete them. Nothing was changed."
    fi
    local phase="none"
    [[ -f "$STATE_DIR/state.env" ]] && phase="$(sed -n 's/^phase=//p' "$STATE_DIR/state.env" | head -n 1)"
    if [[ "$disposable" -gt 0 && "$phase" != "armed" ]]; then
        die "recreate refused: ${disposable} disposable TESTBOT characters still exist. Wipe them first. Protected characters are not a reason to refuse. Nothing was created."
    fi
    if [[ "$existing" -gt 0 && "$phase" == "armed" ]]; then
        if [[ -f "$STATE_DIR/last-wiped-guids.txt" ]] && old_wiped_guids_present; then
            die "recreate refused: a guid from the last wipe is present again. The database is not the population this state armed. Nothing was changed."
        fi
        if [[ ! -f "$STATE_DIR/last-wiped-guids.txt" ]]; then
            printf 'warning: %s is missing, so a restored pre-wipe database cannot be detected on this resume.\n' "$STATE_DIR/last-wiped-guids.txt"
        fi
    fi
    blockers="$(summary_value "$CENSUS_TEXT" blockers)"
    case "$blockers" in
        *names_table_missing*|*wave_table_missing*|*required_table_missing*)
            die "recreate refused: ${blockers}. Nothing was changed."
            ;;
    esac
    if [[ "$disposable" -eq 0 ]]; then
        if [[ "$existing" -eq 0 ]]; then
            clear_wave_admin "$mode" with-cap
        else
            clear_wave_admin "$mode"
        fi
    fi

    local conf_copy="$BACKUP_DIR/aiplayerbot.conf.before-recreate-$(date -u +%Y%m%dT%H%M%SZ)"
    cp -p "$AIPLAYERBOT_CONF" "$conf_copy"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotAccountPrefix" "TESTBOT"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotCharacterCount" "$TARGET_CHARACTERS"
    raise_floor "AiPlayerbot.TestbotAccountCount" "$ACCOUNTS_NEEDED"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotCreateBatch" "0"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotOrganicProgression" "1"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotNativeTaxi" "1"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveEnabled" "1"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveCount" "$WAVE_COUNT"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveSize" "$WAVE_SIZE"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveReleaseLevel" "$RELEASE_LEVEL"
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveReleasePercent" "$RELEASE_PERCENT"
    conf_drop "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveReleaseCount"
    local rate
    rate="$(integer_conf "AiPlayerbot.TestbotWaveLoginsPerMinute" 20)"
    [[ "$rate" -gt 0 ]] || rate=20
    conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.TestbotWaveLoginsPerMinute" "$rate"
    auto_create="$(conf_get "$AIPLAYERBOT_CONF" "AiPlayerbot.RandomBotAutoCreate")"
    if [[ -z "$auto_create" ]] || ! bool_on "$auto_create"; then
        conf_set "$AIPLAYERBOT_CONF" "AiPlayerbot.RandomBotAutoCreate" "1"
    fi
    if [[ "$mode" == "TESTBOT" ]]; then
        floor=$((TARGET_CHARACTERS + $(pinned_count)))
        raise_floor "AiPlayerbot.MinRandomBots" "$floor"
        raise_floor "AiPlayerbot.MaxRandomBots" "$floor"
    else
        printf 'PopulationMode=MIX: MinRandomBots and MaxRandomBots were left as they are. The wave gate still releases %s TESTBOTs first.\n' "$WAVE_SIZE"
    fi
    cat > "$STATE_DIR/state.env" <<EOF
phase=armed
backup_dir=${BACKUP_DIR}
armed_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)
existing_at_arm=${existing}
target_characters=${TARGET_CHARACTERS}
wave_size=${WAVE_SIZE}
wave_count=${WAVE_COUNT}
release_level=${RELEASE_LEVEL}
release_percent=${RELEASE_PERCENT}
EOF
    local budget=$((TARGET_CHARACTERS - existing))
    audit "action=recreate result=ok existing=${existing} next_start_creates=${budget} backup=${BACKUP_DIR} mode=${mode}"
    printf 'recreate prepared. Existing TESTBOT characters=%s. The next manual mangosd start creates %s more through CreateTestbotCharacters, and will not pass %s.\n' \
        "$existing" "$budget" "$TARGET_CHARACTERS"
    printf 'Wave scheduler: first released wave is %s characters. A later wave opens when %s%% of that wave reach level %s. Login ramp stays %s per minute.\n' \
        "$WAVE_SIZE" "$RELEASE_PERCENT" "$RELEASE_LEVEL" "$rate"
    printf 'This command did not insert a character and did not start the server.\n'
}

restore_dumps() {
    local dir="$1"
    gzip -dc "$dir/characters.sql.gz" | mysql_char
    gzip -dc "$dir/logon.sql.gz" | mysql --defaults-extra-file="$MYSQL_CNF" --batch --default-character-set=utf8mb4 "$LOGON_DB"
}

do_rollback() {
    local dir="$1"
    require_stopped "rollback"
    [[ "$CONFIRM" == "ROLLBACK-TESTBOTS" ]] || die "rollback refused: pass --confirm ROLLBACK-TESTBOTS"
    verify_backup_dir "$dir"
    printf 'Restoring %s and %s from %s. This replaces both databases with the backup contents.\n' "$CHAR_DB" "$LOGON_DB" "$dir"
    restore_dumps "$dir"
    local saved="$STATE_DIR/conf-before-rollback-$(date -u +%Y%m%dT%H%M%SZ)"
    mkdir -p "$saved"
    cp -p "$AIPLAYERBOT_CONF" "$saved/aiplayerbot.conf"
    cp -p "$MANGOSD_CONF" "$saved/mangosd.conf"
    cp -p "$dir/aiplayerbot.conf" "$AIPLAYERBOT_CONF"
    cp -p "$dir/mangosd.conf" "$MANGOSD_CONF"
    cat > "$STATE_DIR/state.env" <<EOF
phase=rolled-back
backup_dir=${dir}
rolled_back_at=$(date -u +%Y-%m-%dT%H:%M:%SZ)
conf_saved=${saved}
EOF
    audit "action=rollback result=ok dir=${dir} conf_saved=${saved}"
    printf 'rollback restored the dumps and the conf files from %s\ncurrent conf copies: %s\n' "$dir" "$saved"
}

do_dry_run() {
    local running="no"
    if ! command -v pgrep >/dev/null 2>&1; then
        running="unknown"
    elif pgrep -x mangosd >/dev/null 2>&1 || pgrep -x realmd >/dev/null 2>&1; then
        running="yes"
    fi
    run_census
    printf 'dry-run. Databases and conf files were not changed. Census notes were written under %s.\n' "$STATE_DIR"
    printf 'server_running=%s\n' "$running"
    printf '%s\n' "$CENSUS_TEXT"
    printf 'wipe would delete targets only. Accounts, ai_playerbot_testbot_names, RNDBOT, other characters, Ravanne (970) and Malurith (2190) stay.\n'
    printf 'recreate would set TestbotCharacterCount=%s TestbotAccountCount>=%s waves=%sx%s release=%s%% at level %s. It inserts no characters.\n' \
        "$TARGET_CHARACTERS" "$ACCOUNTS_NEEDED" "$WAVE_COUNT" "$WAVE_SIZE" "$RELEASE_PERCENT" "$RELEASE_LEVEL"
    local blockers
    blockers="$(summary_value "$CENSUS_TEXT" blockers)"
    if [[ "$running" != "no" || "$blockers" != "none" ]] || prefix_is_testbot; then
        printf 'a wipe now would be refused.\n'
        exit 2
    fi
}

do_self_test() {
    local out fail=0
    out="$(mktemp)"
    write_statement_sql wipe "$out" "970,2190" "tw_logon" "1"
    require_sql() {
        grep -Fq "$1" "$out" || { printf 'self-test missing: %s\n' "$1" >&2; fail=1; }
    }
    forbid_sql() {
        grep -Fq "$1" "$out" && { printf 'self-test forbids: %s\n' "$1" >&2; fail=1; }
    }
    require_sql "MAIL_RULE inbound_from_kept_blocks"
    require_sql "MAIL_RULE outbound_to_kept_preserved"
    require_sql "MAIL_RULE between_targets_deleted"
    require_sql "PETITION_RULE target_sign_removed"
    require_sql "PETITION_RULE kept_charter_kept"
    require_sql "PETITION_RULE target_charter_blocked_when_item_not_safe"
    require_sql "INNER JOIN characters c ON c.guid = m.sender"
    require_sql "LEFT JOIN testbot_wipe_target2 s ON s.guid = m.sender"
    require_sql "WHERE s.guid IS NULL"
    require_sql "IF(@mail_value = 0, '', 'mail_items_or_money,')"
    require_sql "IF(@petition + @petition_kept_unsafe = 0, '', 'petition,')"
    require_sql "CREATE TEMPORARY TABLE testbot_wipe_keep_item"
    require_sql "WHERE r.guid IS NULL AND mi.item_guid <> 0"
    require_sql "WHERE @go = 1 AND k.guid IS NULL"
    require_sql "CREATE TEMPORARY TABLE testbot_wipe_mail_drop"
    require_sql "s.guid IS NOT NULL"
    require_sql "c.guid IS NULL AND NOT (m.messageType = 2 AND m.sender = 1)"
    require_sql "DELETE p FROM petition p INNER JOIN testbot_wipe_target t ON t.guid = p.ownerguid WHERE @go = 1"
    require_sql "DELETE s FROM petition_sign s INNER JOIN testbot_wipe_target t ON t.guid = s.playerguid WHERE @go = 1"
    require_sql "@mail_out_after = @mail_out_before"
    require_sql "@mail_out_items_after = @mail_out_items_before"
    require_sql "@mail_out_instance_after = @mail_out_instance_before"
    require_sql "@petition_kept_after = @petition_kept_before"
    require_sql "@petition_kept_sign_after = @petition_kept_sign_before"
    require_sql "@petition_target_left = 0"
    require_sql "@petition_sign_left = 0"
    forbid_sql "IF(@mail_value = 0 AND @mail_out = 0, '', 'mail_items_or_money,')"
    forbid_sql "foreign_mail_item,"
    forbid_sql "IF(@petition = 0 AND @petition_sign = 0, '', 'petition,')"
    forbid_sql "DELETE FROM petition_sign WHERE ownerguid"
    forbid_sql "DELETE m FROM mail m
INNER JOIN testbot_wipe_target t ON t.guid = m.receiver
WHERE @go = 1;"
    rm -f "$out"
    [[ "$fail" -eq 0 ]] || die "self-test failed"
    printf 'self-test ok\n'
}

parse_args() {
    while [[ $# -gt 0 ]]; do
        case "$1" in
            --dry-run) DO_DRY=1 ;;
            --backup) DO_BACKUP=1 ;;
            --wipe) DO_WIPE=1 ;;
            --recreate) DO_RECREATE=1 ;;
            --rollback)
                DO_ROLLBACK=1
                [[ $# -ge 2 ]] || die "--rollback needs a backup directory"
                ROLLBACK_DIR="$2"
                shift
                ;;
            --confirm)
                [[ $# -ge 2 ]] || die "--confirm needs a phrase"
                CONFIRM="$2"
                shift
                ;;
            --backup-dir)
                [[ $# -ge 2 ]] || die "--backup-dir needs a directory"
                BACKUP_DIR_ARG="$2"
                shift
                ;;
            --state-dir)
                [[ $# -ge 2 ]] || die "--state-dir needs a directory"
                STATE_DIR="$2"
                shift
                ;;
            --mangosd-conf)
                [[ $# -ge 2 ]] || die "--mangosd-conf needs a path"
                MANGOSD_CONF_ARG="$2"
                shift
                ;;
            --aiplayerbot-conf)
                [[ $# -ge 2 ]] || die "--aiplayerbot-conf needs a path"
                AIPLAYERBOT_CONF_ARG="$2"
                shift
                ;;
            --clear-stale-lock) DO_CLEAR_LOCK=1 ;;
            --self-test) DO_SELF_TEST=1 ;;
            -h|--help) usage; exit 0 ;;
            *) die "unknown argument: $1" ;;
        esac
        shift
    done
}

main() {
    parse_args "$@"
    local actions=$((DO_DRY + DO_BACKUP + DO_WIPE + DO_RECREATE + DO_ROLLBACK + DO_CLEAR_LOCK + DO_SELF_TEST))
    [[ "$actions" -gt 0 ]] || die "pass --dry-run, --backup, --wipe, --recreate, --self-test, --rollback or --clear-stale-lock"
    if [[ "$DO_DRY" -eq 1 || "$DO_ROLLBACK" -eq 1 || "$DO_CLEAR_LOCK" -eq 1 || "$DO_SELF_TEST" -eq 1 ]]; then
        [[ "$actions" -eq 1 ]] || die "--dry-run, --self-test, --rollback and --clear-stale-lock cannot be combined with other actions"
    fi
    if [[ "$DO_SELF_TEST" -eq 1 ]]; then
        do_self_test
        exit 0
    fi
    if [[ "$DO_WIPE" -eq 1 && "$DO_RECREATE" -eq 1 && "$CONFIRM" != "WIPE-AND-RECREATE-TESTBOTS" ]]; then
        die "combined wipe and recreate requires --confirm WIPE-AND-RECREATE-TESTBOTS"
    fi
    mkdir -p "$STATE_DIR"
    chmod 700 "$STATE_DIR"
    touch "$STATE_DIR/audit.log"
    chmod 600 "$STATE_DIR/audit.log"
    if [[ "$DO_CLEAR_LOCK" -eq 1 ]]; then
        clear_stale_lock
        exit 0
    fi
    resolve_configs
    if [[ "$DO_DRY" -eq 1 ]]; then
        write_mysql_cnf char
        parse_dbinfo "$(conf_get "$MANGOSD_CONF" "LoginDatabase.Info")"
        LOGON_DB="$DB_NAME"
        DB_PASS=""
        do_dry_run
        exit 0
    fi
    acquire_lock
    write_mysql_cnf char
    local char_host="$DB_HOST" char_port="$DB_PORT" char_user="$DB_USER"
    parse_dbinfo "$(conf_get "$MANGOSD_CONF" "LoginDatabase.Info")"
    LOGON_DB="$DB_NAME"
    [[ "$DB_HOST" == "$char_host" && "$DB_PORT" == "$char_port" && "$DB_USER" == "$char_user" ]] || die "character and logon database hosts differ; refusing"
    DB_PASS=""
    if [[ "$DO_ROLLBACK" -eq 1 ]]; then
        do_rollback "$ROLLBACK_DIR"
        exit 0
    fi
    if [[ "$DO_BACKUP" -eq 1 ]]; then
        do_backup
    else
        BACKUP_DIR="$BACKUP_DIR_ARG"
    fi
    if [[ "$DO_WIPE" -eq 1 ]]; then
        [[ -n "${BACKUP_DIR}" ]] || die "wipe refused: run --backup first or pass --backup-dir"
        do_wipe "$BACKUP_DIR"
    fi
    if [[ "$DO_RECREATE" -eq 1 ]]; then
        [[ -n "${BACKUP_DIR}" ]] || BACKUP_DIR="$BACKUP_DIR_ARG"
        do_recreate
    fi
}

main "$@"
