#!/bin/bash

# Set strict PATH for security
PATH=/usr/local/sbin:/usr/local/bin:/usr/sbin:/usr/bin:/sbin:/bin

set -euo pipefail

# Installer version (x.x.x format)
SPARK_INSTALLER_VERSION="2.19.0"

# ── Per-chain footer links (edit this table over time) ────────────────────────
# Controls the two chain-specific links at the bottom of the 'h' console:
#   🔍 Blockchain explorer   and   📈 Trade <Chain>
# One row per chain, pipe-delimited:  <chain>|<block explorer URL>|<exchange URL>
#   - Leave a field empty to hide just that line for the chain
#     (e.g. "foo|https://explorer.foo/|"  -> explorer shown, Trade line hidden).
#   - Omit a chain entirely (e.g. alioth) to hide BOTH lines for it.
# Written to /etc/spark/chain-links.conf on every install/rebuild/update and read
# at runtime by the help screen, keyed on the currently selected chain.
SPARK_CHAIN_LINKS="\
lynx|https://explorer.getlynx.io/|https://freixlite.com/market/LYNX/LTC
infiniloop|https://chainz.cryptoid.info/il8p/|https://freixlite.com/market/IL8P/LTC
"

# Parse command-line arguments
chain_name=""
update_mode=""
rebuild_mode=""
# force_update is set only when 'update' is passed explicitly (by the 'upd'
# alias / documented command), NOT when update mode is auto-detected from an
# existing service (the 12-minute maintenance timer). It forces an
# unconditional binary re-download so 'upd' always replaces the local binary.
force_update=""
# skip_hardening is set by the hidden --shared-host flag. It suppresses the SSH
# hardening and firewall configuration so Spark can be installed alongside
# pre-existing services (web servers, existing SSH/user setup, an existing host
# firewall) without clobbering them. Not advertised in the help/usage text.
skip_hardening=""
# release_channel_arg is set by --prerelease / --stable. Default installs use only
# full GitHub Releases; --prerelease also considers releases marked "pre-release",
# for operators testing a build before it is promoted. Persisted per chain below.
release_channel_arg=""
for arg in "$@"; do
    case "$arg" in
        --chain=*)     chain_name="${arg#--chain=}" ;;
        update)        update_mode="update"; force_update="yes" ;;
        rebuild)       rebuild_mode="rebuild" ;;
        --shared-host) skip_hardening="yes" ;;
        --prerelease)  release_channel_arg="prerelease" ;;
        --stable)      release_channel_arg="stable" ;;
    esac
done

# Persist the shared-host choice to an on-disk marker (NOT /run, which is tmpfs
# and clears on reboot). The 12-minute maintenance timer re-invokes this script
# WITHOUT the flag, so without a marker it would re-apply the firewall and edit
# sshd_config on the next cycle. Reading the marker back keeps every subsequent
# run — timer, 'upd', 'reb' — honoring the original choice.
SHARED_HOST_MARKER="/etc/spark/shared-host"
if [ "$skip_hardening" = "yes" ]; then
    mkdir -p /etc/spark
    touch "$SHARED_HOST_MARKER"
elif [ -f "$SHARED_HOST_MARKER" ]; then
    skip_hardening="yes"
fi

# Derive chain-specific names (default to lynx if no chain specified)
effective_chain_raw="${chain_name:-lynx}"
chain_lower=$(echo "$effective_chain_raw" | tr '[:upper:]' '[:lower:]')
effective_chain="$(echo "$chain_lower" | sed 's/./\U&/')"
daemon_name="${chain_lower}d"
cli_name="${chain_lower}-cli"
tx_name="${chain_lower}-tx"
# Offline wallet tool and util helper. Optional in the release archive: compile.sh
# only started packing them into the CLI zip on 2026-11-29, so earlier releases ship
# without them (see getCompatibleBinary).
wallet_name="${chain_lower}-wallet"
util_name="${chain_lower}-util"
service_name="${chain_lower}.service"
conf_name="${chain_lower}.conf"

# Release channel, persisted per chain for the same reason as the shared-host
# marker: the maintenance timer and 'reb' re-invoke this script without the
# flag, and must keep following the channel the operator chose ('upd' always
# passes one: --stable by default, or --prerelease when asked). Per chain,
# so one chain can test a pre-release while the others stay on full releases.
# --stable removes the marker and returns the chain to the default.
PRERELEASE_MARKER="/etc/spark/prerelease-${chain_lower}"
release_channel="stable"
if [ "$release_channel_arg" = "prerelease" ]; then
    mkdir -p /etc/spark
    touch "$PRERELEASE_MARKER"
    release_channel="prerelease"
elif [ "$release_channel_arg" = "stable" ]; then
    rm -f "$PRERELEASE_MARKER"
elif [ -f "$PRERELEASE_MARKER" ]; then
    release_channel="prerelease"
fi

# Base URL for fetching external helper scripts at runtime
SCRIPT_BASE_URL="https://raw.githubusercontent.com/getlynx/Lynx/main/contrib/installer"

################################################################################
# SPARK INSTALLER
################################################################################
#
# PURPOSE:
#   Spark is a single-daemon deployment for the Lynx Data Storage Network.
#   This script automates the full lifecycle of a Spark on AMD and ARM-based
#   systems (Raspberry Pi, ARM64 servers, etc.) — from initial setup to
#   ongoing maintenance. Multiple chains can run in parallel on the same host.
#
#   Spark runs one daemon per chain. Use 'chain' (or 'c') to switch between
#   installed chains. For managing multiple daemons from a single console,
#   see Beacon (https://github.com/getlynx/Beacon).
#
# AUTHOR: Lynx Core Development Team
# DOCUMENTATION: https://docs.getlynx.io/
#
################################################################################
#
# FUNCTIONALITY OVERVIEW:
#   This script performs the following operations in sequence:
#
#   1. SYSTEM SETUP:
#      - Creates systemd timer ({chain}-install.timer) to run every 12 minutes
#        until the chain has synced, then disables itself
#      - Sets up 4GB swap file if current swap is less than 3GB
#      - Installs respective daemon ARM/AMD binaries if not present
#      - Creates systemd service ({chain}.service) for the daemon
#      - Creates wallet backup service running every 60 minutes
#      - Configures firewall rules and SSH security settings
#
#   2. SPARK CONSOLE:
#      - Adds convenient aliases to ~/.bashrc for common operations
#      - Displays real-time daemon statistics on login
#      - Shows staking performance metrics from wallet RPC
#      - Displays 24-hour and 7-day yield rates based on network block time
#      - Tracks immature stake rewards awaiting maturity
#      - Provides quick access to wallet commands, system monitoring, and logs
#
#   3. DAEMON MAINTENANCE:
#      - Ensures daemon is running
#      - Monitors blockchain synchronization status
#      - Leaves the daemon undisturbed while it syncs
#      - Disables timer once sync is complete
#
#   4. ENHANCED FEATURES:
#      - Smart OS detection with consolidated logic (Debian/RedHat families)
#      - OS-specific service management (sshd vs ssh)
#      - Intelligent locale configuration (skips if already configured)
#      - Robust error handling and logging
#      - Efficient package management and system updates
#      - SSH port management with OS-aware restart commands
#
################################################################################
#
# SPARK CONSOLE COMMANDS (type 'h' to see all):
#   WALLET COMMANDS:
#     gba    - Get wallet balances
#     gna    - Generate new address
#     lag    - List address groupings
#     sta    - Send to address (sender pays the fee)
#     swe    - Sweep a wallet (send all funds, recipient pays fee)
#     bac    - Manual wallet backup
#     lba    - List backup directory contents
#     wdi    - Change to daemon working directory
#
#   DAEMON COMMANDS:
#     lyv    - Show daemon version
#     lyc    - View/edit daemon config file (-e to edit)
#     lyl    - View daemon debug log (default 35 lines, -f for follow)
#     lyr    - Restart daemon (-d to purge debug log)
#     gbi    - Get blockchain info
#     hel    - Show daemon help (with keyword search)
#
#   SYSTEM COMMANDS:
#     lss    - Check daemon service status
#     jou    - View install logs (default 30 lines, -f for follow)
#     upd    - Install or update daemon to latest full release (upd --prerelease: newest pre-release)
#     reb    - Update services, timers, firewall, and aliases
#     usp    - Change SSH port
#     ipt    - List iptables rules (verbose)
#
#   USEFUL COMMANDS:
#     h      - Show Spark console and daemon statistics
#     htop   - Monitor system resources
#
#   HIDDEN/ADVANCED COMMANDS:
#     fire   - Edit firewall script
#     shh    - Edit SSH authorized keys
#     pas    - Toggle password authentication (on/off)
#
################################################################################
#
# SYSTEM REQUIREMENTS:
#   - AMD or ARM architecture (aarch64 or arm*)
#   - Debian/Ubuntu-based or RHEL system (Rocky, AlmaLinux, CentOS, Fedora)
#   - Root privileges
#   - Internet connection
#   - curl
#   - Minimum 4GB RAM recommended
#
# DEPENDENCIES (installed automatically):
#   - systemd
#   - curl, unzip, nano, htop, iptables
#   - fallocate, mkswap, swapon
#   - systemd-cat (for system logging)
#   - awk (for JSON parsing - no jq required)
#
################################################################################
#
# INSTALLATION:
#   Install a Spark for a specific chain:
#   bash <(curl -sL install.getlynx.io) --chain={chain}
#
#   Update an existing Spark daemon:
#   bash <(curl -sL install.getlynx.io) update
#
#   Rebuild Spark (update services, timers, firewall, aliases):
#   reb
#
################################################################################
#
# OPERATION MODES:
#   - INITIAL SETUP: Creates all necessary files and services
#   - MAINTENANCE: Runs every 12 minutes via systemd timer
#   - SYNC MONITORING: Checks sync status; disables the timer once synced
#   - UPDATE: Updates daemon to latest release (use 'update' argument)
#   - REBUILD: Updates services, timers, and aliases (use 'rebuild' argument)
#   - CHAIN FILTER: Specify --chain=<name> to download binaries for a specific
#     chain. If no binary matches, the script exits gracefully.
#
# LOGGING:
#   - All operations are logged to systemd journal
#   - View logs: journalctl -t install.sh -f
#   - Logging is reduced after 6 hours of uptime to prevent spam
#
################################################################################
#
# SECURITY FEATURES:
#   - All file operations use proper permissions
#   - Systemd services run with appropriate security contexts
#   - Swap file has restricted permissions (600)
#   - Strict bash settings (set -euo pipefail)
#   - Firewall configuration with iptables
#   - Boot firewall secures SSH while daemon starts
#   - SSH security hardening options
#   - Password authentication toggle functionality
#
################################################################################
#
# TROUBLESHOOTING:
#   - Check service status: lss (or systemctl status {chain})
#   - View debug logs: lyl -f (or tail -f $WorkingDirectory/debug.log)
#   - Check install logs: jou -f (or journalctl -t install.sh -f)
#   - Restart daemon: lyr (or systemctl restart {chain})
#   - Manual sync check: gbi (or {chain}-cli getblockchaininfo)
#   - Check firewall rules: ipt (or iptables -L -vn)
#   - View SSH config: shh (or nano /root/.ssh/authorized_keys)
#
################################################################################
#
# NETWORK PORTS:
#   - Daemon P2P port: per chain, listed as main.port in {chain}.conf
#   - RPC port: per chain, set by main.rpcport in {chain}.conf (localhost only)
#   - SSH port: configurable via usp command (default varies by system)
#
# FILES CREATED:
#   - /etc/systemd/system/{chain}-install.service
#   - /etc/systemd/system/{chain}-install.timer
#   - /etc/systemd/system/{chain}.service
#   - /etc/systemd/system/{chain}-wallet-backup.service
#   - /etc/systemd/system/{chain}-wallet-backup.timer
#   - /etc/systemd/system/{chain}-patch-firewall.service
#   - /etc/systemd/system/{chain}-patch-firewall.timer
#   - /usr/local/bin/{chain}-backup.sh
#   - /usr/local/bin/chain (chain selector)
#   - /usr/local/bin/c (symlink to chain)
#   - /usr/local/bin/spark-current-chain.sh (sourced helper)
#   - /etc/spark/chains.conf (chain registry)
#   - /etc/spark/chain-links.conf (per-chain explorer/exchange footer links)
#   - /run/spark/current-chain (current selection, tmpfs)
#   - /run/spark/chain-colors (per-chain PS1 color cache, tmpfs)
#   - /swapfile (if needed)
#   - ~/.bashrc (Spark console aliases)
#
################################################################################
#
# DATA DIRECTORY SETUP
#
# PURPOSE:
#   Ensures the chain data directory exists with proper permissions and creates
#   a symbolic link for backward compatibility with legacy configurations.
#
# OPERATIONS:
#   - Creates $WorkingDirectory directory if it doesn't exist
#   - Sets proper ownership (root:root) and permissions (755)
#   - Creates symlink /root/.{chain} -> $WorkingDirectory for compatibility
#
################################################################################

# Journal logging function using systemd-cat
log() {
    echo "$1" | systemd-cat -t install.sh 2>/dev/null || echo "[$(date '+%Y-%m-%d %H:%M:%S')] install.sh: $1" >&2
}

# Atomically refresh /usr/local/bin/install.sh from install.getlynx.io.
# Downloads to a temp file first, verifies it looks like a bash script, then
# mv-replaces. A CDN hiccup or HTML error page leaves the existing installer
# untouched so the systemd timer keeps working.
refreshInstallerFromCDN() {
    local tmp=/usr/local/bin/install.sh.tmp
    log "Updating install.sh at /usr/local/bin for systemd timer."
    if ! curl -sfL --max-time 30 install.getlynx.io -o "$tmp"; then
        log "Failed to fetch install.sh from install.getlynx.io. Keeping existing copy."
        rm -f "$tmp"
        return 0
    fi
    if ! head -n 1 "$tmp" 2>/dev/null | grep -q '^#!/bin/bash'; then
        log "Downloaded install.sh does not start with a bash shebang. Keeping existing copy."
        rm -f "$tmp"
        return 0
    fi
    chmod +x "$tmp"
    mv "$tmp" /usr/local/bin/install.sh
}

# Check if running as root
isRootUser() {
    if [ "$EUID" -ne 0 ]; then
        log "This script must be run as root. Please use sudo or run as root user."
        exit 1
    fi
}

# Set the timezone to America/New_York
setTimeZone() {
    local tz="America/New_York"
    log "Setting system timezone to $tz"
    if command -v timedatectl >/dev/null 2>&1; then
        timedatectl set-timezone "$tz" || log "Failed to set system timezone with timedatectl"
        log "System timezone set to $tz"
    else
        # Fallback for older systems: symlink /etc/localtime
        if [ -f "/usr/share/zoneinfo/$tz" ]; then
            ln -sf "/usr/share/zoneinfo/$tz" /etc/localtime || log "Failed to symlink /etc/localtime to $tz"
            log "System timezone set to $tz (via /etc/localtime symlink)"
        else
            log "Timezone file for $tz not found. Please set timezone manually."
        fi
    fi
}

# Update and upgrade system packages, install required tools
packageInstallAndUpdate() {
    if [ "$os_family" = "debian" ]; then
        log "Updating package lists and upgrading Debian/Ubuntu system..."
        apt-get update -y >/dev/null 2>&1 || log "Failed to update package lists"
        # log "Upgrading installed packages..."
        # apt-get upgrade -y >/dev/null 2>&1 || log "Failed to upgrade packages"
        # log "Performing distribution upgrade..."
        # apt-get dist-upgrade -y >/dev/null 2>&1 || log "Failed to perform distribution upgrade"
        log "Installing required packages (unzip, nano, htop, iptables, curl)..."
        apt-get install -y unzip nano htop iptables curl >/dev/null 2>&1 || log "Failed to install required packages"
    elif [ "$os_family" = "redhat" ]; then
        log "Updating RedHat/Rocky/AlmaLinux system..."
        if command -v dnf >/dev/null 2>&1; then
            log "Refreshing package cache with dnf..."
            dnf makecache -y >/dev/null 2>&1 || log "Failed to refresh package cache"
            # log "Upgrading packages with dnf..."
            # dnf upgrade -y >/dev/null 2>&1 || log "Failed to upgrade packages"
            log "Installing EPEL repository for htop..."
            dnf install -y epel-release >/dev/null 2>&1 || log "Failed to install epel-release"
            log "Installing required packages with dnf (unzip, nano, htop, iptables, curl)..."
            dnf install -y unzip nano htop iptables curl >/dev/null 2>&1 || log "Failed to install required packages"
        else
            log "Refreshing package cache with yum..."
            yum makecache -y >/dev/null 2>&1 || log "Failed to refresh package cache"
            # log "Upgrading packages with yum..."
            # yum upgrade -y >/dev/null 2>&1 || log "Failed to upgrade packages"
            log "Installing EPEL repository for htop..."
            yum install -y epel-release >/dev/null 2>&1 || log "Failed to install epel-release"
            log "Installing required packages with yum (unzip, nano, htop, iptables, curl)..."
            yum install -y unzip nano htop iptables curl >/dev/null 2>&1 || log "Failed to install required packages"
        fi
    else
        log "Unsupported OS family: $os_family"
    fi
    log "System update completed successfully"
}

# Set the working directory variable for use throughout the script
WorkingDirectory=/var/lib/${chain_lower}

cli_flags="-datadir=$WorkingDirectory"

echo "Please wait while the script runs..."

# Create the data directory with proper permissions
mkdir -p $WorkingDirectory
chown root:root $WorkingDirectory
chmod 755 $WorkingDirectory

# Create symbolic link for backward compatibility with legacy configurations
if [ ! -e /root/.${chain_lower} ]; then
    ln -sf $WorkingDirectory /root/.${chain_lower}
fi

# Get system uptime in seconds for conditional logging
uptime_seconds=$(cat /proc/uptime | cut -d' ' -f1 | cut -d'.' -f1)
# Threshold for conditional logging (6 hours = 21600 seconds)
log_threshold_seconds=21600

# Add useful aliases and MOTD to /root/.bashrc
# Uses a single shared block that sources the chain-selector helper.
# Aliases reference $SPARK_* vars so they work for whichever chain is selected.
# The block is idempotent: written once and left alone on subsequent installs.
addAliasesToBashrcFile() {
    local BASHRC="/root/.bashrc"
    local BLOCK_START="# BEGIN spark-aliases"
    local BLOCK_END="# END spark-aliases"

    # Remove any legacy alias block to avoid duplicates
    local LEGACY_START="# === LYNX ALIASES START ==="
    local LEGACY_END="# === LYNX ALIASES END ==="
    if [ -f "$BASHRC" ] && grep -q "$LEGACY_START" "$BASHRC"; then
        sed -i "/$LEGACY_START/,/$LEGACY_END/d" "$BASHRC"
    fi

    # Remove any existing spark-aliases block to update it
    if [ -f "$BASHRC" ] && grep -q "$BLOCK_START" "$BASHRC"; then
        sed -i "/$BLOCK_START/,/$BLOCK_END/d" "$BASHRC"
    fi

    # Write the single shared alias block
    cat <<'SPARKEOF' >> "$BASHRC"
# BEGIN spark-aliases
#
# Spark installer version
SPARK_INSTALLER_VERSION="__SPARK_VERSION__"
#
# Bail out immediately for non-interactive shells (SFTP, scp, rsync, etc.)
case $- in
    *i*) ;;
    *) return ;;
esac
#
# Source the chain-selector helper to set SPARK_* variables
if [ -f /usr/local/bin/spark-current-chain.sh ]; then
    . /usr/local/bin/spark-current-chain.sh
fi
#
# Wrapper functions for chain/c so the current shell picks up the new SPARK_* vars
# (The script at /usr/local/bin/chain writes the file; we re-source to update env.)
chain() { /usr/local/bin/chain "$@"; . /usr/local/bin/spark-current-chain.sh; }
c()     { /usr/local/bin/chain "$@"; . /usr/local/bin/spark-current-chain.sh; }
#
# Shortcut: "c4" (no space) expands to "c 4", etc. The chain selector handles
# the number and prints its normal "Switched to <chain>" confirmation.
for _spark_cn in {1..99}; do
    alias "c${_spark_cn}=c ${_spark_cn}"
done
unset _spark_cn
#
# Helper: ensure a chain is selected before running an alias
_spark_require_chain() {
    if [ -z "${SPARK_CHAIN:-}" ]; then
        echo "No chain selected. Run 'chain' or 'c' to pick one."
        return 1
    fi
    return 0
}
#
# Helper: block SSH/firewall-mutating commands on shared-host installs, where
# Spark deliberately leaves the host's SSH and firewall alone. Prints a notice
# and returns 0 (blocked) when the /etc/spark/shared-host marker exists;
# returns 1 otherwise so normal installs run the command unchanged.
_spark_shared_host_blocked() {
    [ -f /etc/spark/shared-host ] || return 1
    echo "  Disabled on a shared-host install. This Spark node does not manage"
    echo "  the host's SSH or firewall configuration. Use the host's own tools."
    return 0
}
#
# WALLET COMMANDS
gba() { _spark_require_chain && $SPARK_CLI getbalances; }
gb() { gba; }
gna() { _spark_require_chain && $SPARK_CLI getnewaddress; }
gn() { gna; }
lag() { _spark_require_chain && $SPARK_CLI listaddressgroupings; }
la() { lag; }
sta() { _spark_require_chain && $SPARK_CLI sendtoaddress "$1" "$2"; }
sa() { sta "$@"; }
swe() { _spark_require_chain && $SPARK_CLI sendtoaddress "$1" "$($SPARK_CLI getbalance)" "" "" true; }
sw() { swe "$@"; }
ca() { _spark_require_chain && $SPARK_CLI capacity; }
bac() { _spark_require_chain && /usr/local/bin/${SPARK_CHAIN}-backup.sh; }
lba() { _spark_require_chain && cd /var/lib/${SPARK_CHAIN}-backup && ls -lh; }
lun() { _spark_require_chain && $SPARK_CLI listunspent; }
lu() { lun; }
#
# DAEMON COMMANDS
lyv() { _spark_require_chain && $SPARK_CLI -version; }
lv() { lyv; }
gbi() { _spark_require_chain && $SPARK_CLI getblockchaininfo; }
gi() { gbi; }
lyl() { _spark_require_chain || return 1; if [ "$1" = "-f" ]; then tail -n 35 -f "$SPARK_DATADIR/debug.log"; elif [ "${2:-}" = "-f" ]; then tail -n ${1:-35} -f "$SPARK_DATADIR/debug.log"; else tail -n ${1:-35} "$SPARK_DATADIR/debug.log"; fi; }
lyc() { _spark_require_chain || return 1; if [ "$1" = "-e" ]; then nano "$SPARK_CONF" && read -p "Restart daemon to apply config changes? (y/N): " confirm && if [ "$confirm" = "y" ] || [ "$confirm" = "Y" ]; then lyr; else echo "Daemon not restarted."; fi; else cat "$SPARK_CONF"; fi; }
lc() { lyc "$@"; }
lyr() { _spark_require_chain || return 1; if [ "$1" = "-d" ]; then echo "This will permanently delete the debug log and restart the daemon. Node Status staking stats are unaffected."; read -p "Do you want to continue? (y/N): " confirm; if [ "$confirm" = "y" ] || [ "$confirm" = "Y" ]; then systemctl stop $SPARK_CHAIN && rm -rf "$SPARK_DATADIR/debug.log" && systemctl daemon-reload 2>/dev/null && systemctl start --no-block $SPARK_CHAIN && echo "Start queued. Check progress with: lss"; else echo "Operation cancelled."; fi; else systemctl daemon-reload 2>/dev/null; systemctl restart --no-block $SPARK_CHAIN && echo "Restart queued. Check progress with: lss"; fi; }
lr() { lyr "$@"; }
s() { _spark_require_chain || return 1; local cur; cur=$($SPARK_CLI setstaking 2>/dev/null); case "$cur" in true) $SPARK_CLI setstaking false >/dev/null 2>&1 ;; false) $SPARK_CLI setstaking true >/dev/null 2>&1 ;; *) echo "  Could not read staking state for $SPARK_CHAIN"; return 1 ;; esac; c; }
hel() { _spark_require_chain || return 1; if [ -n "$1" ]; then $SPARK_CLI help | grep -i "$1"; else $SPARK_CLI help; fi; }
he() { hel "$@"; }
lss() { _spark_require_chain && systemctl status $SPARK_CHAIN; }
nss() { systemctl status nginx; }
#
# DIRECTORY COMMANDS
wdi() { _spark_require_chain && cd $SPARK_DATADIR && ls -lh; }
wd() { wdi; }
#
# SYSTEM COMMANDS
ipt() { iptables -L -vn; }
fire() { _spark_shared_host_blocked && return 1; nano /usr/local/bin/firewall.sh && echo "Applying firewall changes..." && read -p "Execute firewall script to apply changes? (y/N): " confirm && if [ "$confirm" = "y" ] || [ "$confirm" = "Y" ]; then /usr/local/bin/firewall.sh && echo "Firewall rules updated successfully!"; else echo "Firewall script not executed."; fi; }
usp() { _spark_shared_host_blocked && return 1; update_ssh_port "$1"; }
jou() { if [ "$1" = "-f" ]; then journalctl -t install.sh -f; elif [ "${2:-}" = "-f" ]; then journalctl -t install.sh -n ${1:-30} -f; else journalctl -t install.sh -n ${1:-30}; fi; }
jo() { jou "$@"; }
shh() { _spark_shared_host_blocked && return 1; nano /root/.ssh/authorized_keys && read -p "Restart SSH daemon to apply changes? (y/N): " confirm && if [ "$confirm" = "y" ] || [ "$confirm" = "Y" ]; then systemctl restart sshd 2>/dev/null || systemctl restart ssh 2>/dev/null && echo "SSH daemon restarted successfully"; else echo "SSH daemon not restarted. Changes will take effect after manual restart."; fi; }
pas() { _spark_shared_host_blocked && return 1; local ssh_config="/etc/ssh/sshd_config"; local new_setting; if [ "$1" = "off" ]; then if grep -v "^#" /root/.ssh/authorized_keys | grep -q "ssh-"; then new_setting="PasswordAuthentication no"; else echo "ERROR: Cannot disable password auth - no authorized keys found"; return 1; fi; elif [ "$1" = "on" ]; then new_setting="PasswordAuthentication yes"; else grep "^#*PasswordAuthentication" "$ssh_config"; return 0; fi; sed -i '/^#*PasswordAuthentication/d' "$ssh_config"; echo "$new_setting" >> "$ssh_config"; if [ "$1" = "off" ]; then echo "Password authentication disabled"; else echo "Password authentication enabled"; fi; systemctl restart sshd 2>/dev/null || systemctl restart ssh 2>/dev/null; }
# upd follows full releases unless told otherwise: plain 'upd' passes --stable (which
# also clears a chain's pre-release opt-in), 'upd --prerelease' opts in. The timer and
# 'reb' never pass a channel, so they keep whichever one 'upd' last chose.
upd() { _spark_require_chain || return 1; local ch="--stable"; case "${1:-}" in "") ;; --stable|--prerelease) ch="$1" ;; *) echo "Usage: upd [--prerelease|--stable]"; return 1 ;; esac; bash <(curl -sL install.getlynx.io) update --chain=$SPARK_CHAIN "$ch"; }
reb() { _spark_require_chain && bash <(curl -sL install.getlynx.io) rebuild --chain=$SPARK_CHAIN; }
#
h() { executeHelpCommand; }
pri() { executePriceCommand; }
#
# 1-second-timeout wrapper around $SPARK_CLI. Empty stdout + non-zero exit
# on timeout or daemon error, so callers can distinguish "no value" from 0.
_spark_rpc() {
    timeout 1 $SPARK_CLI "$@" 2>/dev/null
}
#
# Extract a numeric field value from pretty-printed bitcoin-cli JSON. Echoes
# the first matching integer, or empty on no match.
_spark_json_int() {
    awk -v key="\"$1\":" '$1==key { gsub(/[^0-9]/, "", $2); print $2; exit }'
}
#
# Query the daemon for "stakes won" and "blocks in window" in one sweep.
#
#   Output: "<stakes_24h> <stakes_7d> <blocks_24h> <blocks_7d>"
#   On any RPC timeout/error the affected fields become "n/a".
#
# Stakes: listsinceblock starting at tip-2016. A stake counts only when BOTH
#         (a) the tx has the coinstake marker — a send entry with vout==0,
#         amount==0.00000000, at blockindex==1 (the PoS empty-output protocol
#         marker that regular payments never have), AND (b) the wallet has a
#         receive entry for the same txid (i.e., the reward actually landed
#         here). Without (a) we'd miscount plain deposits that happened to be
#         the first tx in a block; without (b) we'd count blocks where our
#         UTXO was staked but the reward went to an external address.
# Blocks: sampled from the 2016-block window between tip and anchor —
#         block rate = (tip_time - anchor_time) / 2016, scaled to 24h/7d.
# Cutoffs: derived from tip_time so ratios stay consistent if the chain is
#          lagging wall-clock (a syncing node shouldn't show 0 stakes).
_spark_wallet_snapshot() {
    local tip tip_hash tip_time anchor anchor_hash anchor_time
    local stakes_24h="n/a" stakes_7d="n/a" blocks_24h="n/a" blocks_7d="n/a"

    tip=$(_spark_rpc getblockcount)
    [[ "$tip" =~ ^[0-9]+$ ]] || { echo "n/a n/a n/a n/a"; return; }

    tip_hash=$(_spark_rpc getblockhash "$tip")
    [[ "$tip_hash" =~ ^[0-9a-f]{64}$ ]] || { echo "n/a n/a n/a n/a"; return; }

    anchor=$((tip - 2016))
    [ "$anchor" -lt 0 ] && anchor=0
    anchor_hash=$(_spark_rpc getblockhash "$anchor")
    [[ "$anchor_hash" =~ ^[0-9a-f]{64}$ ]] || { echo "n/a n/a n/a n/a"; return; }

    tip_time=$(_spark_rpc getblockheader "$tip_hash" | _spark_json_int time)
    anchor_time=$(_spark_rpc getblockheader "$anchor_hash" | _spark_json_int time)

    # Derive block counts from the sampled window if both timestamps came back.
    if [[ "$tip_time" =~ ^[0-9]+$ ]] && [[ "$anchor_time" =~ ^[0-9]+$ ]]; then
        local span_blocks=$((tip - anchor)) span_time=$((tip_time - anchor_time))
        if [ "$span_blocks" -gt 0 ] && [ "$span_time" -gt 0 ]; then
            blocks_24h=$(awk "BEGIN {printf \"%d\", 86400 * $span_blocks / $span_time + 0.5}")
            blocks_7d=$(awk "BEGIN {printf \"%d\", 604800 * $span_blocks / $span_time + 0.5}")
        fi
    fi

    # Anchor stake-count window to tip_time when available so a lagging chain
    # still reports meaningful ratios; fall back to wall-clock otherwise.
    local ref_time
    if [[ "$tip_time" =~ ^[0-9]+$ ]]; then
        ref_time="$tip_time"
    else
        ref_time=$(date +%s)
    fi
    local cutoff_24h=$((ref_time - 86400)) cutoff_7d=$((ref_time - 604800))

    local txns
    txns=$(_spark_rpc listsinceblock "$anchor_hash")
    if [ -n "$txns" ]; then
        read -r stakes_24h stakes_7d < <(printf '%s\n' "$txns" | awk -v c24="$cutoff_24h" -v c7d="$cutoff_7d" '
            BEGIN { n24=0; n7=0 }
            /^[[:space:]]*\{[[:space:]]*$/ {
                cat=""; bi=-1; t=0; txid=""; vout=-1; amt=""; next
            }
            /^[[:space:]]*\},?[[:space:]]*$/ {
                if (txid != "") {
                    # PoS coinstake marker: empty 0-value send at vout 0 of a blockindex-1 tx
                    if (cat == "send" && vout == 0 && amt == "0.00000000" && bi == 1) {
                        is_stake[txid] = 1
                        stake_time[txid] = t
                    }
                    # Wallet received a paid output of this tx (reward landed here)
                    if (cat == "receive") has_reward[txid] = 1
                }
                next
            }
            $1 == "\"category\":"   { v=$2; gsub(/[",]/, "", v); cat=v }
            $1 == "\"blockindex\":" { v=$2; gsub(/,/, "", v);    bi=v+0 }
            $1 == "\"vout\":"       { v=$2; gsub(/,/, "", v);    vout=v+0 }
            $1 == "\"amount\":"     { v=$2; gsub(/,/, "", v);    amt=v }
            $1 == "\"time\":"       { v=$2; gsub(/,/, "", v);    t=v+0 }
            $1 == "\"txid\":"       { v=$2; gsub(/[",]/, "", v); txid=v }
            END {
                for (tx in is_stake) {
                    if (has_reward[tx] && stake_time[tx] > 0) {
                        if (stake_time[tx] >= c7d) n7++
                        if (stake_time[tx] >= c24) n24++
                    }
                }
                printf "%d %d\n", n24, n7
            }
        ')
        [[ "$stakes_24h" =~ ^[0-9]+$ ]] || stakes_24h="n/a"
        [[ "$stakes_7d"  =~ ^[0-9]+$ ]] || stakes_7d="n/a"
    fi

    echo "$stakes_24h $stakes_7d $blocks_24h $blocks_7d"
}
#
# Format a decimal as USD with thousand-separators. Passes through "n/a".
_spark_format_usd() {
    [ "$1" = "n/a" ] && { echo "n/a"; return; }
    local formatted int_part dec_part int_with_commas
    formatted=$(awk "BEGIN {printf \"%.2f\", $1}" 2>/dev/null || echo "0.00")
    int_part=$(echo "$formatted" | cut -d. -f1)
    dec_part=$(echo "$formatted" | cut -d. -f2)
    int_with_commas=$(echo "$int_part" | sed -e :a -e 's/\(.*[0-9]\)\([0-9]\{3\}\)/\1,\2/;ta')
    echo "${int_with_commas}.${dec_part}"
}
#
# Multiply two decimals and format as USD. Returns "n/a" if either operand is "n/a".
_spark_usd_product() {
    { [ "$1" = "n/a" ] || [ "$2" = "n/a" ]; } && { echo "n/a"; return; }
    local raw
    raw=$(awk "BEGIN {printf \"%.2f\", $1 * $2}" 2>/dev/null || echo "0.00")
    _spark_format_usd "$raw"
}
#
# Function to display aliases in a nicely formatted MOTD (uses SPARK_* vars)
executeHelpCommand() {
    _spark_require_chain || return 1
    echo ""
    echo ""
    local chain_upper
    chain_upper=$(echo "$SPARK_CHAIN" | tr '[:lower:]' '[:upper:]')
    local chain_cap
    chain_cap=$(echo "$SPARK_CHAIN" | sed 's/./\U&/')

    # Stake and block counts via wallet RPC. Each call has a 1s timeout;
    # any unknown field is rendered as "n/a" rather than a misleading zero.
    local stakes_won stakes_won_7d blocks_24h blocks_7d
    read -r stakes_won stakes_won_7d blocks_24h blocks_7d < <(_spark_wallet_snapshot)
    [ -n "$stakes_won" ]    || stakes_won="n/a"
    [ -n "$stakes_won_7d" ] || stakes_won_7d="n/a"
    [ -n "$blocks_24h" ]    || blocks_24h="n/a"
    [ -n "$blocks_7d" ]     || blocks_7d="n/a"

    # Yield% = stakes_won / blocks_in_window. Needs both numbers and a nonzero
    # denominator; otherwise n/a.
    local percent_yield percent_yield_7d
    if [ "$stakes_won" = "n/a" ] || [ "$blocks_24h" = "n/a" ] || [ "$blocks_24h" = "0" ]; then
        percent_yield="n/a"
    else
        percent_yield=$(awk "BEGIN {printf \"%.3f%%\", $stakes_won * 100 / $blocks_24h}")
    fi
    if [ "$stakes_won_7d" = "n/a" ] || [ "$blocks_7d" = "n/a" ] || [ "$blocks_7d" = "0" ]; then
        percent_yield_7d="n/a"
    else
        percent_yield_7d=$(awk "BEGIN {printf \"%.3f%%\", $stakes_won_7d * 100 / $blocks_7d}")
    fi

    # Immature UTXOs via listunspent; n/a if RPC times out.
    local immature_utxos listunspent_json
    listunspent_json=$(_spark_rpc listunspent)
    if [ -n "$listunspent_json" ]; then
        immature_utxos=$(printf '%s\n' "$listunspent_json" | awk '/"confirmations":/ {gsub(/[^0-9]/, "", $2); conf = $2 + 0; if (conf < 31 && conf > 0) count++} END {print count+0}')
        [[ "$immature_utxos" =~ ^[0-9]+$ ]] || immature_utxos="n/a"
    else
        immature_utxos="n/a"
    fi

    local wallet_balance
    wallet_balance=$(_spark_rpc getbalance)
    [ -n "$wallet_balance" ] || wallet_balance="n/a"

    local version_info
    version_info=$($SPARK_CLI -version 2>/dev/null | head -1 || echo "Unknown")
    [ -z "$version_info" ] && version_info="Unknown"

    local title="${chain_cap} Spark for the Lynx Data Storage Network"
    local width=64
    local pad=$(( (width - ${#title}) / 2 ))
    printf "%*s%s\n" "$pad" "" "$title"
    echo ""
    echo "  NODE STATUS:"
    echo "    🎯 Stakes won in last 24 hours: $stakes_won"
    echo "    📊 24-hour yield rate (stakes/blocks): $percent_yield"
    echo "    🎯 Stakes won in last 7 days: $stakes_won_7d"
    echo "    📊 7-day yield rate (stakes/blocks): $percent_yield_7d"
    echo "    🔄 Immature transactions (< 31 confirmations): $immature_utxos"
    echo "    💰 Current wallet balance: $wallet_balance"
    echo ""
    echo "  DAEMON COMMANDS:"
    echo "    lyl [lines] [-f]       - View daemon debug log (default 35)"
    echo "    lyv                    - Show daemon version"
    echo "    lyr [-d]               - Restart daemon (-d to purge debug)"
    echo "    lyc [-e]               - View/edit daemon conf (-e to edit)"
    echo "    gbi                    - Get blockchain info"
    echo "    s                      - Toggle staking on/off for current chain"
    echo "    hel [keyword]          - Show daemon help (keyword search)"
    echo ""
    echo "  WALLET COMMANDS:"
    echo "    gba                    - Get wallet balances"
    echo "    gna                    - Generate new address"
    echo "    lag                    - List address groupings"
    echo "    sta [address] [amount] - Send to address (sender pays fee)"
    echo "    swe [address]          - Sweep a wallet (receiver pays fee)"
    echo "    bac                    - Manual wallet backup"
    echo "    lba                    - List backup directory contents"
    echo "    lun                    - List unspent transaction outputs (UTXOs)"
    echo "    pri                    - Show wallet value in USD"
    echo ""
    echo "  SYSTEM COMMANDS:"
    echo "    lss                    - Check systemd service status"
    echo "    jou [lines] [-f]       - View install logs (default 30)"
    echo "    upd                    - Install or update daemon to latest full release"
    echo "    upd --prerelease       - Install or update daemon to newest pre-release"
    echo "    reb                    - Update services, timers, firewall, and aliases"
    # On shared-host installs (Spark's SSH/firewall management is disabled) hide
    # the commands that would touch the host's SSH or firewall configuration, so
    # they aren't run by accident long after this install method is forgotten.
    if [ ! -f /etc/spark/shared-host ]; then
        echo "    usp [port]             - Change SSH port"
    fi
    echo "    wdi                    - Change to daemon working directory"
    if [ ! -f /etc/spark/shared-host ]; then
        echo "    ipt                    - List iptables rules"
    fi
    echo "    chain / c              - Switch between installed chains"
    echo ""
    echo "  USEFUL COMMANDS:"
    echo "    htop                   - Monitor system resources"
    echo "    h                      - Show this help message again"
    echo ""
    echo "  📚 Complete project documentation: https://docs.getlynx.io/"
    echo "  💾 Store files permanently: https://clevver.org/"
    # Chain-specific footer links, keyed on the selected chain. A missing chain
    # or an empty field hides that line (see SPARK_CHAIN_LINKS in the installer
    # header, written to /etc/spark/chain-links.conf).
    local _explorer_url="" _exchange_url="" _lk_chain _lk_explorer _lk_exchange
    if [ -f /etc/spark/chain-links.conf ]; then
        while IFS='|' read -r _lk_chain _lk_explorer _lk_exchange || [ -n "$_lk_chain" ]; do
            [ "$_lk_chain" = "$SPARK_CHAIN" ] || continue
            _explorer_url="$_lk_explorer"
            _exchange_url="$_lk_exchange"
            break
        done < /etc/spark/chain-links.conf
    fi
    if [ -n "$_explorer_url" ]; then
        echo "  🔍 Blockchain explorer: $_explorer_url"
    fi
    if [ -n "$_exchange_url" ]; then
        echo "  📈 Trade ${chain_cap}: $_exchange_url"
    fi
    echo "  🔢 Spark: v${SPARK_INSTALLER_VERSION:-unknown}"
    echo ""
    echo ""
}
#
# Function to display wallet value and price information
executePriceCommand() {
    _spark_require_chain || return 1
    echo ""

    local wallet_balance
    wallet_balance=$(_spark_rpc getbalance)
    [ -n "$wallet_balance" ] || wallet_balance="n/a"

    # Fetch LYNX price from API with random endpoint selection and fallback
    local price_usd=""
    local api_endpoints=(
        "https://api-one.ewm-cx.info/api/v1/price/getPriceByCoin?symbol=LYNX"
        "https://api-two.ewm-cx.net/api/v1/price/getPriceByCoin?symbol=LYNX"
    )
    local first_index=$((RANDOM % 2))
    local second_index=$((1 - first_index))
    local api_response extracted_price

    api_response=$(curl -s --max-time 3 "${api_endpoints[$first_index]}" 2>/dev/null)
    if [ -n "$api_response" ]; then
        extracted_price=$(echo "$api_response" | awk -F'"priceUSD":"' '{print $2}' | awk -F'"' '{print $1}')
        [ -n "$extracted_price" ] && price_usd="$extracted_price"
    fi
    if [ -z "$price_usd" ]; then
        api_response=$(curl -s --max-time 3 "${api_endpoints[$second_index]}" 2>/dev/null)
        if [ -n "$api_response" ]; then
            extracted_price=$(echo "$api_response" | awk -F'"priceUSD":"' '{print $2}' | awk -F'"' '{print $1}')
            [ -n "$extracted_price" ] && price_usd="$extracted_price"
        fi
    fi
    [ -z "$price_usd" ] && price_usd="0.00000000"

    # Stake counts via wallet RPC; n/a on timeout. Block counts in the
    # snapshot aren't used here.
    local stakes_won_24h stakes_won_7d _blocks_24h _blocks_7d
    read -r stakes_won_24h stakes_won_7d _blocks_24h _blocks_7d < <(_spark_wallet_snapshot)
    [ -n "$stakes_won_24h" ] || stakes_won_24h="n/a"
    [ -n "$stakes_won_7d" ]  || stakes_won_7d="n/a"

    local wallet_value_usd staking_yield_24h_usd staking_yield_7d_usd
    wallet_value_usd=$(_spark_usd_product "$wallet_balance" "$price_usd")
    staking_yield_24h_usd=$(_spark_usd_product "$stakes_won_24h" "$price_usd")
    staking_yield_7d_usd=$(_spark_usd_product "$stakes_won_7d" "$price_usd")

    local estimated_monthly_stakes staking_yield_monthly_usd
    if [ "$stakes_won_7d" = "n/a" ]; then
        estimated_monthly_stakes="n/a"
        staking_yield_monthly_usd="n/a"
    else
        estimated_monthly_stakes=$((stakes_won_7d * 4))
        staking_yield_monthly_usd=$(_spark_usd_product "$estimated_monthly_stakes" "$price_usd")
    fi

    echo "  PRICE INFORMATION:"
    if [ "$wallet_value_usd" = "n/a" ]; then
        echo "    💵 Wallet value (USD): n/a"
    else
        echo "    💵 Wallet value (USD): \$$wallet_value_usd"
    fi
    echo ""
    echo "    🎯 Staking Yield (USD):"
    if [ "$staking_yield_24h_usd" = "n/a" ]; then
        echo "        24-hour yield:     n/a"
    else
        echo "        24-hour yield:     \$$staking_yield_24h_usd ($stakes_won_24h stakes)"
    fi
    if [ "$staking_yield_7d_usd" = "n/a" ]; then
        echo "        7-day yield:       n/a"
    else
        echo "        7-day yield:       \$$staking_yield_7d_usd ($stakes_won_7d stakes)"
    fi
    if [ "$staking_yield_monthly_usd" = "n/a" ]; then
        echo "        Estimated monthly: n/a"
    else
        echo "        Estimated monthly: \$$staking_yield_monthly_usd (~$estimated_monthly_stakes stakes)"
    fi
    echo ""

    local amounts=(1 10 100 1000 10000 100000 1000000 10000000 100000000)
    local labels=("1 LYNX" "10 LYNX" "100 LYNX" "1,000 LYNX" "10,000 LYNX" "100,000 LYNX" "1,000,000 LYNX" "10,000,000 LYNX" "100,000,000 LYNX")
    echo "    💲 LYNX Price List (USD):"
    local i=0
    for amt in "${amounts[@]}"; do
        local val
        val=$(_spark_usd_product "$amt" "$price_usd")
        if [ "$val" = "n/a" ]; then
            printf "        %-22s n/a\n" "${labels[$i]}:"
        else
            printf "        %-22s \$%s\n" "${labels[$i]}:" "$val"
        fi
        i=$((i + 1))
    done
    echo ""
}
#
# Function to update SSH port
update_ssh_port() {
    if [ -z "$1" ]; then
        local current_port
        current_port=$(grep "^#*Port" /etc/ssh/sshd_config | head -1 | sed 's/^#*Port[[:space:]]*//')
        [ -z "$current_port" ] && current_port="22"
        echo "Current SSH port: $current_port"
        echo ""
        echo "Usage: usp <new_port>"
        echo "Example: usp 2222"
        return 0
    fi
    local new_port="$1"
    local current_port
    if ! [[ "$new_port" =~ ^[0-9]+$ ]] || [ "$new_port" -lt 1 ] || [ "$new_port" -gt 65535 ]; then
        echo "ERROR: Invalid port number. Must be between 1 and 65535."
        return 1
    fi
    current_port=$(grep "^#*Port" /etc/ssh/sshd_config | head -1 | sed 's/^#*Port[[:space:]]*//')
    [ -z "$current_port" ] && current_port="22"
    if [ "$new_port" = "$current_port" ]; then
        echo "SSH is already on port $new_port."
        return 0
    fi
    echo "Current SSH port: $current_port"
    echo "New SSH port: $new_port"
    echo ""
    echo "WARNING: This will change the SSH port and reboot the device!"
    echo ""
    read -p "Do you want to continue? (y/N): " confirm
    [[ ! "$confirm" =~ ^[Yy]$ ]] && echo "Operation cancelled." && return 1
    echo "Updating sshd_config..."
    sed -i "s/^#*Port.*/Port $new_port/" /etc/ssh/sshd_config
    echo "Updating SPARK firewall rules..."
    (
        flock -w 10 200 || { echo "ERROR: Could not acquire firewall lock."; return 1; }
        # Swap the SSH ACCEPT rule in the SPARK parent chain
        iptables -D SPARK -p tcp --dport "$current_port" -j ACCEPT 2>/dev/null || true
        iptables -C SPARK -p tcp --dport "$new_port" -j ACCEPT 2>/dev/null || \
            iptables -I SPARK 3 -p tcp --dport "$new_port" -j ACCEPT
    ) 200>/var/lock/spark-iptables
    echo "Restarting SSH daemon..."
    if systemctl restart sshd 2>/dev/null || systemctl restart ssh 2>/dev/null; then
        echo "SSH daemon restarted successfully"
    else
        echo "ERROR: Failed to restart SSH daemon"
        return 1
    fi
    echo ""
    echo "SSH port updated successfully to $new_port"
    echo "Connect to the new port: ssh -p $new_port root@$(curl -s --max-time 3 ifconfig.me 2>/dev/null || echo 'YOUR_SERVER_IP')"
}
#
# Login-time notice: show which chain is selected (or prompt if none)
if [ -n "${SPARK_CHAIN:-}" ]; then
    executeHelpCommand
else
    echo ""
    echo "  No chain selected. Run 'chain' or 'c' to pick one."
    echo ""
fi
cd /root
#
# END spark-aliases
SPARKEOF

    # Replace version placeholder with actual version (heredoc is single-quoted so
    # variables aren't expanded inside it)
    sed -i "s/__SPARK_VERSION__/$SPARK_INSTALLER_VERSION/" "$BASHRC"
}

# Function to clean up multiple consecutive empty lines in bashrc
truncateFileSpace() {
    local BASHRC="/root/.bashrc"

    # Only proceed if the file exists
    if [ ! -f "$BASHRC" ]; then
        return
    fi

    # Use sed to replace multiple consecutive empty lines with single empty lines
    # This pattern matches 2 or more consecutive empty lines and replaces them with 1
    sed -i '/^$/N;/^\n$/D' "$BASHRC"

    log "Cleaned up multiple empty lines in $BASHRC"
}

# Register this chain in /etc/spark/chains.conf and install chain selector
# Creates: /etc/spark/chains.conf, /usr/local/bin/chain, /usr/local/bin/c (symlink),
#          /usr/local/bin/spark-current-chain.sh
registerChainAndInstallSelector() {
    # --- Chain registry ---
    mkdir -p /etc/spark
    local registry="/etc/spark/chains.conf"
    touch "$registry"
    if ! grep -qx "$chain_lower" "$registry" 2>/dev/null; then
        echo "$chain_lower" >> "$registry"
        log "Registered $chain_lower in $registry."
    fi

    # --- Per-chain footer links (source of truth: SPARK_CHAIN_LINKS in header) ---
    # Rewritten every run so edits to the header table propagate on install/reb.
    printf '%s\n' "$SPARK_CHAIN_LINKS" > /etc/spark/chain-links.conf
    log "Wrote per-chain footer links to /etc/spark/chain-links.conf."

    # --- Ensure /run/spark exists (tmpfs, cleared on reboot) ---
    mkdir -p /run/spark

    # --- Install /usr/local/bin/chain selector ---
    cat <<'CHAINEOF' > /usr/local/bin/chain
#!/bin/bash
# chain — Spark chain selector
# Usage: chain [<name|number>|--show|--clear]

REGISTRY="/etc/spark/chains.conf"
CURRENT="/run/spark/current-chain"

if [ ! -f "$REGISTRY" ] || [ ! -s "$REGISTRY" ]; then
    echo "No chains registered in $REGISTRY."
    exit 1
fi

# Read registry into an array, sorted alphabetically so menu order is
# independent of install order.
mapfile -t chains < <(LC_ALL=C sort -u "$REGISTRY")

# Per-chain color with greedy collision resolution + cache.
# 100-color palette from the xterm 256-color cube (no grays, no too-dark).
# Chains are processed in registry order; each chain takes its hashed slot,
# or walks forward to the next free slot if that slot is already claimed.
# Resolved assignments cache at /run/spark/chain-colors (tmpfs) and regenerate
# only when /etc/spark/chains.conf changes. Lookup is pure-bash (no forks).
# Keep palette + resolver in sync with spark-current-chain.sh.
_SPARK_PALETTE=(
    20 21 26 27 32 33 38 39 44 45
    50 51 56 57 62 63 68 69 74 75
    80 81 86 87 92 93 98 99 104 105
    110 111 116 117 122 123 128 129 134 135
    140 141 146 147 152 153 158 159 164 165
    170 171 176 177 182 183 190 191 196 197
    202 203 208 209 214 215 220 221 226 227
    22 28 34 40 46 82 118 154
    124 130 136 142 148 160 166 172 178 184
    198 199 200 201 204 205 206 207 210 211 212 213
)
# djb2 hash, pure bash — avoids forking cksum per chain during cache rebuild.
_spark_hash_mod100() {
    local s="$1" i c h=5381
    for ((i=0; i<${#s}; i++)); do
        printf -v c '%d' "'${s:i:1}"
        h=$(( (h * 33 + c) & 0x7fffffff ))
    done
    printf '%d' $((h % 100))
}
_spark_rebuild_color_cache() {
    local tmp="/run/spark/chain-colors.tmp.$$"
    mkdir -p /run/spark 2>/dev/null || return 1
    local -a used=()
    local chain idx slot
    : > "$tmp"
    while IFS= read -r chain || [ -n "$chain" ]; do
        [ -z "$chain" ] && continue
        idx=$(_spark_hash_mod100 "$chain")
        slot=$idx
        while [ -n "${used[$slot]:-}" ]; do
            slot=$(( (slot + 1) % 100 ))
            [ "$slot" = "$idx" ] && break
        done
        used[$slot]=1
        printf '%s %s\n' "$chain" "${_SPARK_PALETTE[$slot]}" >> "$tmp"
    done < "$REGISTRY"
    mv -f "$tmp" "/run/spark/chain-colors" 2>/dev/null
}
_chain_color() {
    local cache="/run/spark/chain-colors"
    if [ ! -f "$cache" ] || [ "$REGISTRY" -nt "$cache" ]; then
        _spark_rebuild_color_cache
    fi
    local c col
    while IFS=' ' read -r c col; do
        [ "$c" = "$1" ] && { printf '%s' "$col"; return 0; }
    done < "$cache" 2>/dev/null
    local idx
    idx=$(_spark_hash_mod100 "$1")
    printf '%s' "${_SPARK_PALETTE[$idx]}"
}
_colorize_chain() {
    local color
    color=$(_chain_color "$1")
    printf '\033[1;38;5;%sm%s\033[0m' "$color" "$1"
}

# Display the numbered menu. For each active chain, fetches wallet state
# (balance + chain tip from getbalances, where the balance is mature plus
# immature coin), staking state, the running daemon's version, and the expected
# interval between staking wins via background RPC
# calls (5s timeout each). The calls fan out both across chains and within each
# chain, so menu latency stays bounded by the slowest single RPC regardless of
# chain count. The 5s ceiling is generous enough that healthy daemons under
# contention still report in (1s was too tight and dropped columns under load),
# but tight enough that a hung daemon can't stall the menu indefinitely.
# Chain's getbalances embeds lastprocessedblock.height inline, so balance +
# height come from one call. Every chain — running or not — also reports a
# version: getnetworkinfo's subversion for a live daemon, the on-disk binary's
# -version otherwise. The win estimate shows only for a daemon confirmed to be
# staking — stopped or staking-off chains get "-", since a wallet that isn't
# trying to win has no win rate. Balance, height, staking state and the win
# estimate are always
# queried fresh; only the two version answers are cached, each keyed on
# something that changes exactly when the answer does. Whether to ask for the
# estimate at all is predicted from the previous draw's staking state, so idle
# chains don't pay for a value that won't be shown.
_show_menu() {
    echo ""
    echo "  Installed chains:"
    echo ""

    # One systemctl call for every unit at once instead of one per chain: with
    # a dozen chains the serial spawns were a measurable slice of the menu's
    # latency. Output is blank-line-separated blocks of Key=Value, and a unit
    # that doesn't exist still returns a well-formed inactive block. MainPID
    # comes back in the same call and keys the version cache below — it changes
    # exactly when a daemon restarts, which is exactly when a cached running
    # version stops being valid.
    local -a active=() units=()
    local cname
    for cname in "${chains[@]}"; do units+=("${cname}.service"); done

    local -A mainpid=()
    local line key val unit_id="" unit_state="" unit_pid=""
    while IFS= read -r line; do
        case "$line" in
            "") # end of a block — commit what we gathered
                cname="${unit_id%.service}"
                if [ -n "$cname" ]; then
                    [ "$unit_state" = "active" ] && active+=("$cname")
                    mainpid[$cname]="$unit_pid"
                fi
                unit_id=""; unit_state=""; unit_pid=""
                continue ;;
        esac
        key="${line%%=*}"; val="${line#*=}"
        case "$key" in
            Id)          unit_id="$val" ;;
            ActiveState) unit_state="$val" ;;
            MainPID)     unit_pid="$val" ;;
        esac
    done < <(systemctl show -p Id -p ActiveState -p MainPID "${units[@]}" 2>/dev/null)
    # systemctl omits the trailing blank line, so flush the last block.
    if [ -n "$unit_id" ]; then
        cname="${unit_id%.service}"
        [ "$unit_state" = "active" ] && active+=("$cname")
        mainpid[$cname]="$unit_pid"
    fi

    # Fan out queries in parallel across every chain — stopped ones still
    # contribute a version from their binary.
    local tmpdir
    tmpdir=$(mktemp -d /run/spark/menu.XXXXXX 2>/dev/null) || tmpdir=$(mktemp -d)

    # Version answers get cached on tmpfs across menu draws. Both caches key on
    # something that changes exactly when the answer does — the binary's mtime
    # for the on-disk version, the daemon's PID for the running one — so a warm
    # cache is never stale, and a cold one costs what it always did.
    local vercache="/run/spark/vercache"
    mkdir -p "$vercache" 2>/dev/null || vercache="$tmpdir"

    for cname in "${chains[@]}"; do
        (
            cli_bin="/usr/local/bin/${cname}-cli"
            [ -x "$cli_bin" ] || exit 0

            # On-disk version, the answer for a stopped chain and the fallback
            # when getnetworkinfo doesn't come back. -nt is a shell builtin, so
            # a warm cache costs no process at all — this used to exec the
            # binary and an awk on every single draw. First line of -version
            # reads "Lynx Core RPC client version v27.1.1"; take the last word.
            dcache="$vercache/${cname}.disk"
            dver=""
            if [ -s "$dcache" ] && [ ! "$cli_bin" -nt "$dcache" ]; then
                read -r dver < "$dcache" || :
            else
                dver=$("$cli_bin" -version 2>/dev/null) || :
                dver="${dver%%$'\n'*}"
                dver="${dver##* }"
                [ -n "$dver" ] && printf '%s\n' "$dver" > "$dcache"
            fi
            [ -n "$dver" ] && printf '%s\n' "$dver" > "$tmpdir/${cname}.disk"
            [ -n "$dver" ] && printf '%s\n' "$dver" > "$tmpdir/${cname}.ver"

            is_up=0
            for a in "${active[@]}"; do [ "$a" = "$cname" ] && is_up=1 && break; done
            [ "$is_up" = "1" ] || exit 0

            # A running daemon can't change version without restarting, and a
            # restart always changes MainPID, so the PID is a sound cache key.
            # On a hit, getnetworkinfo drops out of the batch below entirely.
            pid="${mainpid[$cname]:-0}"
            rcache="$vercache/${cname}.run.${pid}"
            need_net=1
            if [ "$pid" != "0" ] && [ -s "$rcache" ]; then
                read -r rver < "$rcache" || :
                if [ -n "$rver" ]; then
                    printf '%s\n' "$rver" > "$tmpdir/${cname}.ver"
                    need_net=0
                fi
            fi

            # The win estimate is only ever displayed for a staking wallet, so
            # asking a non-staking chain for it is a wasted round trip — and on
            # a host where most chains sit idle that's most of the calls. But
            # the answer that decides it (setstaking) lands in the same round as
            # the estimate, so gating one on the other would put a second round
            # trip on the critical path for every staking chain.
            #
            # Instead, speculate from what setstaking said last draw. Staking
            # state changes when someone toggles it, which is far rarer than
            # pressing 'c', so the guess is nearly always right: idle chains
            # stop paying for an estimate nobody sees, and staking chains still
            # finish in one round. A wrong guess costs one extra round trip for
            # that chain alone, and only in the direction that needs it.
            #
            # The hint never reaches the display — what gets rendered still
            # comes from this draw's setstaking, so a stale hint can cost a
            # round trip but can never show a wrong answer. No hint yet means
            # fetch, matching the old unconditional behaviour on a cold cache.
            hint="$vercache/${cname}.stkhint"
            want_rate=1
            if [ -s "$hint" ]; then
                read -r hval < "$hint" || :
                [ "$hval" = "true" ] || want_rate=0
            fi

            # Issue the RPCs concurrently rather than in sequence, so a chain's
            # cost is one round trip and not the sum of them. The estimate is
            # never cached across 'c' presses — it moves with difficulty and
            # the UTXO set, so a stale one would be misleading.
            #
            # getblockrate without an argument, not `getblockrate true`. The
            # bare form returns the expected interval between wins; `true`
            # returns interval-minus-time-since-your-last-win, a countdown.
            # The countdown was the wrong question: it clamps to zero the
            # moment a win runs late, and roughly a third of intervals do
            # (waits are exponential, so ~e^-1 of them exceed the mean), which
            # parked most rows at "0m 0s" regardless of how well funded they
            # were. The interval is a property of stake weight against
            # difficulty, so it answers what this column is for — is the
            # wallet funded enough to win, and how often.
            timeout 5 "$cli_bin" -datadir="/var/lib/${cname}" getbalances 2>/dev/null > "$tmpdir/${cname}.bals" &
            timeout 5 "$cli_bin" -datadir="/var/lib/${cname}" setstaking  2>/dev/null > "$tmpdir/${cname}.stk" &
            if [ "$want_rate" = "1" ]; then
                timeout 5 "$cli_bin" -datadir="/var/lib/${cname}" getblockrate 2>/dev/null > "$tmpdir/${cname}.rate" &
            fi
            if [ "$need_net" = "1" ]; then
                timeout 5 "$cli_bin" -datadir="/var/lib/${cname}" getnetworkinfo 2>/dev/null > "$tmpdir/${cname}.net" &
            fi
            wait

            # Record this draw's answer for the next one, then correct a guess
            # that came out wrong. Only the false->true direction needs fixing;
            # guessing true when staking is off just discards a reply, which is
            # what every draw used to do for every idle chain.
            stk=""
            [ -s "$tmpdir/${cname}.stk" ] && { read -r stk < "$tmpdir/${cname}.stk" || :; }
            printf '%s\n' "$stk" > "$hint" 2>/dev/null || :
            if [ "$stk" = "true" ] && [ "$want_rate" = "0" ]; then
                timeout 5 "$cli_bin" -datadir="/var/lib/${cname}" getblockrate 2>/dev/null > "$tmpdir/${cname}.rate" || :
            fi

            # One getbalances call yields the balance and
            # lastprocessedblock.height (chain tip), replacing what used to
            # be two RPCs. awk takes the first "trusted" and first "immature"
            # lines (both from the mine block, which precedes any watchonly
            # one) and the lone "height" line under lastprocessedblock.
            #
            # The displayed balance is mine.trusted + mine.immature. Staking
            # rewards land immature and sit there for 31 confirmations, so a
            # trusted-only figure silently omits every recent win — on an
            # actively staking wallet that reads as "my coins went missing".
            # Maturity is a spending constraint, not a question the menu is
            # answering: "what do I hold?" wants both states counted.
            #
            # Summed in fixed-point satoshis rather than as floats: whole and
            # fractional halves are added as separate integers and carried, so
            # the eight decimal places stay exact no matter how large the
            # balance grows.
            if [ -s "$tmpdir/${cname}.bals" ]; then
                awk -F: -v balf="$tmpdir/${cname}.bal" -v hgtf="$tmpdir/${cname}.hgt" '
                    function addamt(v,   p, w, f) {
                        gsub(/[[:space:],]/, "", v)
                        p = index(v, ".")
                        if (p) { w = substr(v, 1, p - 1); f = substr(v, p + 1) }
                        else   { w = v; f = "" }
                        while (length(f) < 8) f = f "0"
                        whole += w + 0
                        frac  += substr(f, 1, 8) + 0
                    }
                    /"trusted":/  && !b { addamt($2); b=1 }
                    /"immature":/ && !m { addamt($2); m=1 }
                    /"height":/   && !h { v=$2; gsub(/[[:space:],]/,"",v); print v > hgtf; h=1 }
                    END {
                        if (b || m) {
                            whole += int(frac / 100000000)
                            frac  = frac % 100000000
                            printf "%d.%08d\n", whole, frac > balf
                        }
                    }
                ' "$tmpdir/${cname}.bals"
            fi

            # What's actually running beats what's on disk: a chain upgraded
            # but not yet restarted reports the old version here. subversion
            # reads "/Lynx Core:27.1.1/", optionally with a "(comment)" tail.
            # Parsed in bash to save the awk fork, then cached under the PID so
            # later draws skip the RPC until this daemon restarts.
            if [ -s "$tmpdir/${cname}.net" ]; then
                sub=""
                while IFS= read -r line || [ -n "$line" ]; do
                    case "$line" in
                        *'"subversion"'*)
                            sub="${line#*: }"
                            sub="${sub#\"}"
                            sub="${sub%%\"*}"
                            break ;;
                    esac
                done < "$tmpdir/${cname}.net"
                sub=${sub##*:}
                sub=${sub%%/*}
                sub=${sub%%'('*}
                if [ -n "$sub" ]; then
                    printf 'v%s\n' "$sub" > "$tmpdir/${cname}.ver"
                    if [ "$pid" != "0" ]; then
                        rm -f "$vercache/${cname}".run.* 2>/dev/null || :
                        printf 'v%s\n' "$sub" > "$rcache"
                    fi
                fi
            fi

            # getblockrate reports the expected hours between staking wins as
            # a float. Skipped outright unless staking is on, since the render
            # would discard it.
            #
            # The unit scales with the value — "3m 45s", "2h 15m", "3d 4h" —
            # rather than the flat minutes-and-seconds this used to print
            # under a 99m cap. A countdown could be capped harmlessly because
            # it only ever shrank, but an interval is unbounded: a thinly
            # funded chain can genuinely expect days between wins, and that is
            # exactly the row whose real number matters most, since it's the
            # one telling the user to add funds. Every form is 7 characters up
            # to 99 days, so the column stays the width it already was; past
            # that it degrades to a bare "153d" rather than inventing a unit.
            #
            # Zero means the daemon couldn't estimate at all, which in
            # practice means no stake-eligible UTXOs — coin that's too young,
            # too old, too shallow, or locked. That's a funding answer, not a
            # duration, so it gets a word instead of "0m 0s".
            #
            # The zero test reads the hours the RPC actually returned, before
            # any rounding here, so a wallet expecting a win inside a second
            # renders "< 1s" rather than being called unstaked — the exact
            # opposite of the truth about the best-funded chain on a host.
            #
            # That only stretches so far. getblockrate emits four decimal
            # places of hours, so anything under 0.36s arrives as 0.0000 and
            # is indistinguishable from no-eligible-stake before this script
            # ever sees it; such a wallet still reads "no stake". Difficulty
            # retargeting is what keeps that rare — it climbs until the
            # network's expected spacing holds, which pins a dominant staker's
            # interval near block time rather than near zero. It takes a stake
            # influx that difficulty hasn't caught up with yet to get there,
            # and it resolves itself as the chain retargets. Fixing it
            # properly means more precision from the RPC, which is not this
            # script's to change.
            if [ "$stk" = "true" ] && [ -s "$tmpdir/${cname}.rate" ]; then
                awk -v out="$tmpdir/${cname}.eta" 'NR==1 && $1+0==$1 {
                    sec = $1 * 3600
                    if (sec <= 0) { printf "no stake\n" > out; next }
                    if (sec < 1)  { printf "< 1s\n" > out; next }
                    t = int(sec + 0.5)
                    if (t < 3600)        { printf "%dm %ds\n", int(t/60), t%60 > out }
                    else if (t < 86400)  { printf "%dh %dm\n", int(t/3600), int((t%3600)/60) > out }
                    else if (t < 8640000){ printf "%dd %dh\n", int(t/86400), int((t%86400)/3600) > out }
                    else                 { printf "%dd\n", int(t/86400) > out }
                }' "$tmpdir/${cname}.rate"
            fi

            rm -f "$tmpdir/${cname}.bals" "$tmpdir/${cname}.net" "$tmpdir/${cname}.rate"
        ) &
    done
    wait

    # Slurp every value into memory in one pass. The width scan and the render
    # both need all of it, and reading with the `read` builtin means the whole
    # pass costs no processes — it used to be an awk per field here and a cat
    # per field again below, which on a dozen chains was ~100 serial forks.
    local -A vbal=() vhgt=() vver=() vdisk=() veta=() vstk=()
    local slot
    for cname in "${chains[@]}"; do
        for slot in bal hgt ver disk eta stk; do
            local val=""
            [ -s "$tmpdir/${cname}.${slot}" ] && { read -r val < "$tmpdir/${cname}.${slot}" || :; }
            case "$slot" in
                bal)  vbal[$cname]="$val" ;;
                hgt)  vhgt[$cname]="$val" ;;
                ver)  vver[$cname]="$val" ;;
                disk) vdisk[$cname]="$val" ;;
                eta)  veta[$cname]="$val" ;;
                stk)  vstk[$cname]="$val" ;;
            esac
        done
    done

    # Widest chain name (for name-column padding — _colorize_chain emits
    # ANSI escapes so we can't use %-Ns), then widest balance, height, version
    # and ETA string so each column right-justifies to fit the largest value.
    local max_name=0 max_bal=0 max_hgt=0 max_ver=0 max_eta=0
    for cname in "${chains[@]}"; do
        [ "${#cname}" -gt "$max_name" ] && max_name=${#cname}
        [ "${#vbal[$cname]}" -gt "$max_bal" ] && max_bal=${#vbal[$cname]}
        [ "${#vhgt[$cname]}" -gt "$max_hgt" ] && max_hgt=${#vhgt[$cname]}
        [ "${#vver[$cname]}" -gt "$max_ver" ] && max_ver=${#vver[$cname]}
        [ "${#veta[$cname]}" -gt "$max_eta" ] && max_eta=${#veta[$cname]}
    done
    # Floor at "0.00000000" so the column doesn't collapse when no balances came back.
    [ "$max_bal" -lt 10 ] && max_bal=10
    # Floor height column at 7 chars so it stays stable across early-chain heights.
    [ "$max_hgt" -lt 7 ] && max_hgt=7
    # Floor version column at "v27.1.1" width so a chain whose binary didn't
    # answer doesn't shrink the column out from under the ones that did.
    [ "$max_ver" -lt 7 ] && max_ver=7
    # Floor the win column at the width every scaled form shares ("59m 59s",
    # "23h 59m", "99d 23h"). Longer values — "no stake", or a bare day count
    # past 99 days — widen it through the scan above.
    [ "$max_eta" -lt 7 ] && max_eta=7

    # Width of the widest menu index so single-digit rows right-justify under
    # double-digit ones; otherwise "10)" pushes every later column one right.
    local idx_w=${#chains[@]}
    idx_w=${#idx_w}

    # Staking-slot is two visible columns (one emoji or two spaces) so the
    # daemon badge always lines up vertically across rows.
    local i=1 is_active marker badge bal hgt ver disk eta stk staking_slot pad extra name_len
    local stale_rows=0
    # One read of the current-chain marker rather than a cat per row.
    local cur=""
    [ -s "$CURRENT" ] && { read -r cur < "$CURRENT" || :; }
    for cname in "${chains[@]}"; do
        marker=""
        [ "$cur" = "$cname" ] && marker=" *"
        is_active=0
        for a in "${active[@]}"; do [ "$a" = "$cname" ] && is_active=1 && break; done

        # Balance and height are wallet state, so only a running daemon has
        # them; version is present either way. Missing values render as an
        # empty right-justified field, keeping the columns to the right in
        # place instead of sliding left.
        bal="${vbal[$cname]}"
        hgt="${vhgt[$cname]}"
        ver="${vver[$cname]}"
        disk="${vdisk[$cname]}"
        eta="${veta[$cname]}"

        if [ "$is_active" = "1" ]; then
            badge="🟢"
            stk="${vstk[$cname]}"
            case "$stk" in
                true)  staking_slot="⚡" ;;
                false) staking_slot="💤" ;;
                *)     staking_slot="  " ;;
            esac
        else
            badge="🔴"
            staking_slot="  "
            stk=""
        fi

        # A win interval only means something while the wallet is actually
        # staking. A stopped daemon can't answer getblockrate at all, and one
        # with staking off isn't trying to win — quoting how often it would
        # win if it were trying reads as a forecast of something that isn't
        # happening. Same for a daemon that didn't report its staking state,
        # or a build without the RPC: absent confirmation that staking is on,
        # show "-" rather than guess.
        if [ "$is_active" != "1" ] || [ "$stk" != "true" ] || [ -z "$eta" ]; then
            eta="-"
        fi

        # Every row carries at least the ETA placeholder, so the column block
        # is always built. Blank balance/height/version stay as padded empty
        # fields so nothing to their right shifts out of line.
        name_len=${#cname}
        [ -n "$marker" ] && name_len=$((name_len + 2))
        # +4 (not +2) reserves 2 cols for the asterisk on every row so
        # marker rows don't push the balance column right by one.
        pad=$(( max_name + 4 - name_len ))
        [ "$pad" -lt 1 ] && pad=1
        # Two spaces between balance, height, version and ETA so the columns
        # read as distinct values rather than one run-on number.
        extra=$(printf "%*s%*s  %*s  %*s  %*s" "$pad" "" "$max_bal" "$bal" "$max_hgt" "$hgt" "$max_ver" "$ver" "$max_eta" "$eta")
        # A running daemon older than the binary on disk was upgraded but
        # never restarted. Flag it with the pending version so the row says
        # what a restart would get you, not just that something's off. The
        # arrow carries the meaning on its own for mono terminals; amber is
        # reinforcement. It trails every aligned column (so it sits past the
        # ETA, not beside the version) — keeping it inside the padded fields
        # would need ANSI-aware width math for no real gain.
        if [ "$is_active" = "1" ] && [ -n "$disk" ] && [ "$ver" != "$disk" ]; then
            extra+=$(printf ' \033[1;38;5;214m↑ %s\033[0m' "$disk")
            stale_rows=$((stale_rows + 1))
        fi

        printf "    %s %s %*d) %b%s%s\n" "$staking_slot" "$badge" "$idx_w" "$i" "$(_colorize_chain "$cname")" "$marker" "$extra"
        i=$((i + 1))
    done

    rm -rf "$tmpdir" 2>/dev/null

    # Legend. The rows are dense and unlabelled — six values per line with no
    # headers — so without this the only way to learn what a column means is to
    # already know. It sits below the chains and above the prompt: read after
    # the thing it explains, and still on screen while the 15s timer runs.
    #
    # Column headers were the other option, but each row leads with two emoji
    # whose rendered width varies by terminal, so a header could never be
    # reliably aligned over them. A legend below sidesteps that entirely and
    # has room to spell out the meanings, which is what the columns actually
    # need — "win" or "height" as a bare header wouldn't have explained much.
    #
    # Entries are listed in the order the columns appear, each behind a plain
    # text label so the emoji sit in the description and nothing has to line up
    # against them. Grey keeps the whole block quieter than the chain rows.
    local dim='\033[38;5;245m' off='\033[0m'
    printf "\n${dim}    Columns, left to right:${off}\n"
    printf "${dim}      staking   ⚡ on   💤 off   (blank when the daemon is stopped)${off}\n"
    printf "${dim}      daemon    🟢 running   🔴 stopped${off}\n"
    printf "${dim}      chain     number and name; * marks the selected chain${off}\n"
    printf "${dim}      balance   spendable plus immature coin, added together${off}\n"
    printf "${dim}      height    height of the last block this chain processed${off}\n"
    printf "${dim}      version   version the daemon is running${off}\n"
    # Only explain the arrow on menus that actually show one. Indented under
    # the version line because that's the column it annotates.
    if [ "$stale_rows" -gt 0 ]; then
        printf "${dim}                \033[1;38;5;214m↑${off}${dim} = newer binary installed; restart to run it${off}\n"
    fi
    printf "${dim}      win       expected time between staking wins; - if idle${off}\n"
    printf "${dim}                \"no stake\" = no coin currently eligible to stake${off}\n"
    echo ""
}

# Select a chain by name or number; write to current-chain file
_select_chain() {
    local input="$1"
    local selected=""

    # Try as a number first
    if [[ "$input" =~ ^[0-9]+$ ]]; then
        local idx=$((input - 1))
        if [ "$idx" -ge 0 ] && [ "$idx" -lt "${#chains[@]}" ]; then
            selected="${chains[$idx]}"
        else
            echo "Invalid number: $input (valid range: 1-${#chains[@]})"
            return 1
        fi
    else
        # Try as a name
        local name_lower
        name_lower=$(echo "$input" | tr '[:upper:]' '[:lower:]')
        for cname in "${chains[@]}"; do
            if [ "$cname" = "$name_lower" ]; then
                selected="$cname"
                break
            fi
        done
    fi

    if [ -z "$selected" ]; then
        echo "Unknown chain: $input"
        return 1
    fi

    mkdir -p /run/spark
    echo "$selected" > "$CURRENT"
    local color
    color=$(_chain_color "$selected")
    printf "  Switched to \033[1;38;5;%sm%s\033[0m\n" "$color" "$selected"
    return 0
}

# --- Handle arguments ---
case "${1:-}" in
    --show)
        if [ -f "$CURRENT" ] && [ -s "$CURRENT" ]; then
            cat "$CURRENT"
        else
            echo "No chain selected."
            exit 1
        fi
        ;;
    --clear)
        rm -f "$CURRENT"
        echo "Chain selection cleared."
        ;;
    "")
        # No args: auto-select if one chain, otherwise interactive menu
        if [ "${#chains[@]}" -eq 1 ]; then
            _select_chain "${chains[0]}"
        else
            _show_menu
            if [ -t 0 ]; then
                if ! read -t 15 -p "  Select chain (number or name, 15s timeout): " choice; then
                    echo ""
                    echo "  Timed out. No change made."
                elif [ -n "$choice" ]; then
                    _select_chain "$choice"
                fi
            else
                echo "Non-interactive shell — pass a chain name or number as argument."
                exit 1
            fi
        fi
        ;;
    *)
        # Direct switch by name or number
        _select_chain "$1"
        ;;
esac
CHAINEOF
    chmod +x /usr/local/bin/chain

    # Create 'c' shortcut symlink
    ln -sf /usr/local/bin/chain /usr/local/bin/c

    # --- Install /usr/local/bin/spark-current-chain.sh (sourced by aliases) ---
    cat <<'HELPEREOF' > /usr/local/bin/spark-current-chain.sh
#!/bin/bash
# spark-current-chain.sh — Sourced by .bashrc to export SPARK_* variables.
# Reads the currently selected chain from /run/spark/current-chain.
# If no chain is selected:
#   - Interactive shell: shows a notice (does NOT auto-prompt to avoid blocking)
#   - Non-interactive shell: silently skips

_SPARK_CURRENT_FILE="/run/spark/current-chain"
_SPARK_REGISTRY="/etc/spark/chains.conf"

# Auto-select if only one chain is registered and none is selected
if [ ! -f "$_SPARK_CURRENT_FILE" ] || [ ! -s "$_SPARK_CURRENT_FILE" ]; then
    if [ -f "$_SPARK_REGISTRY" ] && [ -s "$_SPARK_REGISTRY" ]; then
        _spark_count=$(wc -l < "$_SPARK_REGISTRY")
        if [ "$_spark_count" -eq 1 ]; then
            mkdir -p /run/spark
            head -1 "$_SPARK_REGISTRY" > "$_SPARK_CURRENT_FILE"
        fi
        unset _spark_count
    fi
fi

if [ -f "$_SPARK_CURRENT_FILE" ] && [ -s "$_SPARK_CURRENT_FILE" ]; then
    SPARK_CHAIN=$(cat "$_SPARK_CURRENT_FILE")
    SPARK_DATADIR="/var/lib/${SPARK_CHAIN}"
    SPARK_CONF="${SPARK_DATADIR}/${SPARK_CHAIN}.conf"
    SPARK_SERVICE="${SPARK_CHAIN}.service"

    SPARK_CLI="${SPARK_CHAIN}-cli -datadir=${SPARK_DATADIR}"

    export SPARK_CHAIN SPARK_DATADIR SPARK_CONF SPARK_SERVICE SPARK_CLI
else
    # No chain selected — clear vars
    unset SPARK_CHAIN SPARK_DATADIR SPARK_CONF SPARK_SERVICE SPARK_CLI 2>/dev/null
fi

# Define a wrapper function for every installed chain's CLI so that running
# "<chain>-cli <args>" auto-injects -datadir. The RPC port needs no flag: each
# chain's CLI defaults to its own chain's port, matching its daemon.
if [ -f "$_SPARK_REGISTRY" ] && [ -s "$_SPARK_REGISTRY" ]; then
    while IFS= read -r _spark_c; do
        [ -n "$_spark_c" ] || continue
        eval "${_spark_c}-cli() { command /usr/local/bin/${_spark_c}-cli -datadir=/var/lib/${_spark_c} \"\$@\"; }"
    done < "$_SPARK_REGISTRY"
    unset _spark_c
fi
unset _SPARK_CURRENT_FILE _SPARK_REGISTRY

# Per-chain color with greedy collision resolution + cache.
# Keep palette + resolver in sync with /usr/local/bin/chain.
# Hot path (cache hit): one stat + pure-bash file read, no forks.
_SPARK_PALETTE=(
    20 21 26 27 32 33 38 39 44 45
    50 51 56 57 62 63 68 69 74 75
    80 81 86 87 92 93 98 99 104 105
    110 111 116 117 122 123 128 129 134 135
    140 141 146 147 152 153 158 159 164 165
    170 171 176 177 182 183 190 191 196 197
    202 203 208 209 214 215 220 221 226 227
    22 28 34 40 46 82 118 154
    124 130 136 142 148 160 166 172 178 184
    198 199 200 201 204 205 206 207 210 211 212 213
)
# djb2 hash in pure bash. Sets _SPARK_HASH.
_spark_hash_mod100() {
    local s="$1" i c h=5381
    for ((i=0; i<${#s}; i++)); do
        printf -v c '%d' "'${s:i:1}"
        h=$(( (h * 33 + c) & 0x7fffffff ))
    done
    _SPARK_HASH=$(( h % 100 ))
}
# Rebuild /run/spark/chain-colors from registry with greedy walk.
_spark_rebuild_color_cache() {
    local tmp="/run/spark/chain-colors.tmp.$$"
    mkdir -p /run/spark 2>/dev/null || return 1
    local -a used=()
    local chain slot
    : > "$tmp"
    while IFS= read -r chain || [ -n "$chain" ]; do
        [ -z "$chain" ] && continue
        _spark_hash_mod100 "$chain"
        slot=$_SPARK_HASH
        while [ -n "${used[$slot]:-}" ]; do
            slot=$(( (slot + 1) % 100 ))
            [ "$slot" = "$_SPARK_HASH" ] && break
        done
        used[$slot]=1
        printf '%s %s\n' "$chain" "${_SPARK_PALETTE[$slot]}" >> "$tmp"
    done < /etc/spark/chains.conf
    mv -f "$tmp" /run/spark/chain-colors 2>/dev/null
}
# Resolve a chain's color. Sets SPARK_COLOR. No subshells on cache hit.
_spark_resolve_color() {
    SPARK_COLOR=""
    [ -n "$1" ] || return 1
    if [ ! -f /run/spark/chain-colors ] || [ /etc/spark/chains.conf -nt /run/spark/chain-colors ]; then
        _spark_rebuild_color_cache
    fi
    local c col
    while IFS=' ' read -r c col; do
        if [ "$c" = "$1" ]; then
            SPARK_COLOR="$col"
            return 0
        fi
    done < /run/spark/chain-colors 2>/dev/null
    _spark_hash_mod100 "$1"
    SPARK_COLOR="${_SPARK_PALETTE[$_SPARK_HASH]}"
}

# Inject chain name into PS1 with its resolved color.
if [ -n "${SPARK_CHAIN:-}" ]; then
    _spark_resolve_color "$SPARK_CHAIN"
    PS1="\u@\h-\[\e[1;38;5;${SPARK_COLOR}m\]${SPARK_CHAIN}\[\e[0m\]:\w\\$ "
    unset SPARK_COLOR _SPARK_HASH
else
    PS1='\u@\h:\w\$ '
fi
HELPEREOF
    chmod +x /usr/local/bin/spark-current-chain.sh

    log "Installed chain selector (/usr/local/bin/chain, /usr/local/bin/c) and helper (/usr/local/bin/spark-current-chain.sh)."
}

# Create per-chain install.service and install.timer if not present
createInstallServiceUnit() {
    local install_service="${chain_lower}-install.service"
    local install_timer="${chain_lower}-install.timer"
    log "Checking for the existence of /etc/systemd/system/$install_service and /etc/systemd/system/$install_timer."
    if [ ! -f /etc/systemd/system/$install_service ] || [ ! -f /etc/systemd/system/$install_timer ]; then
        log "Creating /etc/systemd/system/$install_service and /etc/systemd/system/$install_timer."
        cat <<EOF > /etc/systemd/system/$install_service
[Unit]
Description=Run install.sh every 12 minutes for ${effective_chain}
Documentation=https://docs.getlynx.io/

[Service]
Type=simple
ExecStart=/usr/local/bin/install.sh --chain=${chain_lower}
StandardOutput=journal
StandardError=journal
Environment=HOME=/root
WorkingDirectory=/root
EOF

        cat <<EOF > /etc/systemd/system/$install_timer
[Unit]
Description=Run install.sh every 12 minutes for ${effective_chain}
Documentation=https://docs.getlynx.io/

[Timer]
OnBootSec=15sec
OnUnitActiveSec=12min
AccuracySec=5sec
Unit=$install_service
Persistent=false

[Install]
WantedBy=timers.target
EOF
        log "Executing daemon-reload for new /etc/systemd/system/$install_service and /etc/systemd/system/$install_timer."
        systemctl daemon-reload 2>/dev/null
        log "Enabled systemd for new /etc/systemd/system/$install_timer."
        systemctl enable $install_timer >/dev/null 2>&1
        log "/etc/systemd/system/$install_service and /etc/systemd/system/$install_timer created and enabled. Timer will start after installation completes."

        # Disable firewalld and SELinux on RHEL-based systems. Skipped on shared
        # hosts (--shared-host) so we never tear down an existing host firewall
        # or SELinux policy that other services on the box rely on.
        log "Checking for RHEL-based system to disable firewalld and SELinux."
        if [ "$skip_hardening" = "yes" ]; then
            log "Shared-host mode: skipping firewalld/SELinux changes."
        elif [ "$os_family" = "redhat" ]; then
            log "Checking for firewalld to disable on RHEL-based system."
            # Disable firewalld if installed
            if systemctl list-unit-files | grep -q firewalld; then
                log "Disabling firewalld on RHEL-based system..."
                systemctl stop firewalld 2>/dev/null || log "firewalld was not running"
                systemctl disable firewalld 2>/dev/null || log "firewalld was not enabled"
                log "firewalld disabled"
            else
                log "firewalld is not installed - skipping"
            fi

            # Disable SELinux if running
            if command -v getenforce >/dev/null 2>&1; then
                current_selinux=$(getenforce 2>/dev/null)
                if [ "$current_selinux" = "Enforcing" ] || [ "$current_selinux" = "Permissive" ]; then
                    log "Disabling SELinux (currently: $current_selinux)..."
                    setenforce 0 2>/dev/null || log "Failed to set SELinux to permissive mode"
                    if [ -f "/etc/selinux/config" ]; then
                        sed -i 's/SELINUX=enforcing/SELINUX=disabled/' /etc/selinux/config
                        sed -i 's/SELINUX=permissive/SELINUX=disabled/' /etc/selinux/config
                        log "SELinux disabled in config. Will take effect after reboot."
                    else
                        log "SELinux config file not found - SELinux may not be properly installed"
                    fi
                else
                    log "SELinux is already disabled (current state: $current_selinux)"
                fi
            else
                log "SELinux is not installed - skipping"
            fi
        else
            log "Not a RHEL-based system - skipping"
        fi

        log "Installation of ${effective_chain} has begun. The install timer will manage ongoing maintenance."
        echo ""
        echo ""
        echo "Installation of ${effective_chain} has begun. Please wait..."
        echo ""
        echo ""
    else
        log "/etc/systemd/system/$install_service and /etc/systemd/system/$install_timer already exist. Skipping creation."
    fi
}

# Create one-shot services and timers that fetch and run the wallet-backup
# patch scripts. One timer (7s) ensures /usr/local/bin/{chain}-backup.sh is
# installed; a second timer (8s) ensures the {chain}-wallet-backup service/timer
# pair is installed. Each timer self-disables once its target exists.
patchWalletBackup() {
    local backup_service_unit="${chain_lower}-wallet-backup.service"
    local backup_timer_unit="${chain_lower}-wallet-backup.timer"
    local script_service_unit="${chain_lower}-patch-wallet-backup-script.service"
    local script_timer_unit="${chain_lower}-patch-wallet-backup-script.timer"
    local timer_service_unit="${chain_lower}-patch-wallet-backup-timer.service"
    local timer_timer_unit="${chain_lower}-patch-wallet-backup-timer.timer"

    # Service that fetches and runs patch_wallet_backup_script.sh
    cat <<EOF > /etc/systemd/system/$script_service_unit
[Unit]
Description=Install ${effective_chain} wallet backup script
Documentation=https://docs.getlynx.io/

[Service]
Type=oneshot
ExecStart=/bin/bash -c 'curl -sfL $SCRIPT_BASE_URL/patch_wallet_backup_script.sh | bash -s'
Environment=CHAIN_LOWER=$chain_lower
Environment=EFFECTIVE_CHAIN=$effective_chain
Environment=CLI_NAME=$cli_name
Environment="CLI_FLAGS=$cli_flags"
Environment=CONF_NAME=$conf_name
Environment=WORKING_DIRECTORY=$WorkingDirectory
Environment=TIMER_UNIT=$script_timer_unit
StandardOutput=journal
StandardError=journal
EOF

    cat <<EOF > /etc/systemd/system/$script_timer_unit
[Unit]
Description=Run ${chain_lower}-patch-wallet-backup-script every 7 seconds until installed

[Timer]
OnBootSec=7sec
OnUnitActiveSec=7sec
AccuracySec=1sec
Unit=$script_service_unit
Persistent=false

[Install]
WantedBy=timers.target
EOF

    # Service that fetches and runs patch_wallet_backup_timer.sh
    cat <<EOF > /etc/systemd/system/$timer_service_unit
[Unit]
Description=Install ${effective_chain} wallet backup service and timer
Documentation=https://docs.getlynx.io/

[Service]
Type=oneshot
ExecStart=/bin/bash -c 'curl -sfL $SCRIPT_BASE_URL/patch_wallet_backup_timer.sh | bash -s'
Environment=CHAIN_LOWER=$chain_lower
Environment=EFFECTIVE_CHAIN=$effective_chain
Environment=SERVICE_NAME=$service_name
Environment=WORKING_DIRECTORY=$WorkingDirectory
Environment=BACKUP_SERVICE_UNIT=$backup_service_unit
Environment=BACKUP_TIMER_UNIT=$backup_timer_unit
Environment=TIMER_UNIT=$timer_timer_unit
StandardOutput=journal
StandardError=journal
EOF

    cat <<EOF > /etc/systemd/system/$timer_timer_unit
[Unit]
Description=Run ${chain_lower}-patch-wallet-backup-timer every 8 seconds until installed

[Timer]
OnBootSec=8sec
OnUnitActiveSec=8sec
AccuracySec=1sec
Unit=$timer_service_unit
Persistent=false

[Install]
WantedBy=timers.target
EOF

    systemctl daemon-reload 2>/dev/null
    systemctl enable "$script_timer_unit" >/dev/null 2>&1
    systemctl start "$script_timer_unit" 2>/dev/null
    systemctl enable "$timer_timer_unit" >/dev/null 2>&1
    systemctl start "$timer_timer_unit" 2>/dev/null
    log "Created and started $script_timer_unit and $timer_timer_unit for wallet backup setup."
}

# Set up swap expansion as an external patch triggered after boot
patchSwap() {
    local service_unit="${chain_lower}-patch-swap.service"
    local timer_unit="${chain_lower}-patch-swap.timer"
    local attempt_file="/run/spark/${chain_lower}-patch-swap-attempts"

    cat <<EOF > /etc/systemd/system/$service_unit
[Unit]
Description=Expand swap to 4GB for ${effective_chain}
Documentation=https://docs.getlynx.io/

[Service]
Type=oneshot
ExecStart=/bin/bash -c 'curl -sfL $SCRIPT_BASE_URL/patch_swap.sh | bash -s'
Environment=TIMER_UNIT=$timer_unit
Environment=ATTEMPT_FILE=$attempt_file
StandardOutput=journal
StandardError=journal
EOF

    cat <<EOF > /etc/systemd/system/$timer_unit
[Unit]
Description=Run ${chain_lower}-patch-swap every 5 seconds until complete

[Timer]
OnBootSec=2sec
OnUnitActiveSec=5sec
AccuracySec=1sec
Unit=$service_unit
Persistent=false

[Install]
WantedBy=timers.target
EOF

    systemctl daemon-reload 2>/dev/null
    systemctl enable "$timer_unit" >/dev/null 2>&1
    systemctl start "$timer_unit" 2>/dev/null
    log "Created and started $timer_unit to expand swap if needed."
}

# Detect OS details for binary selection
# Sets os_name, os_version, os_major_version for use in binary selection
# This function is called before downloading or updating
# It sources /etc/os-release and parses the relevant fields
# Example: os_name=debian, os_version=11, os_major_version=11
# Combined function to detect OS family and detailed information
# This helps select the correct release asset for the system
getSystemDetails() {
    log "Detecting OS information..."

    if [ -f /etc/os-release ]; then
        source /etc/os-release

        # Set OS family (basic categorization)
        case "$ID" in
            debian|ubuntu)
                os_family="debian"
                ;;
            rhel|centos|fedora|rocky|almalinux|ol)
                os_family="redhat"
                ;;
            *)
                os_family="$ID"
                ;;
        esac

        # Set detailed OS info
        os_name=$(echo "$ID" | tr '[:upper:]' '[:lower:]')
        os_version=$(echo "$VERSION_ID" | tr -d '"')

        if [ "$os_family" = "redhat" ]; then
            os_major_version=$(echo "$os_version" | cut -d. -f1)
        else
            os_major_version="$os_version"
        fi

        log "Detected: $os_name $os_version (Family: $os_family)"
    else
        os_family="unknown"
        os_name="unknown"
        os_version="unknown"
        os_major_version="unknown"
        log "Could not detect OS information"
    fi
}

# Configure system locale for UTF-8 support
configureLocale() {
    local preferredLocale="en_US.UTF-8"
    local preferredLocaleFile="/etc/locale.gen"

    # Check if locale is already properly configured
    if [ -n "${LANG:-}" ] && [ -n "${LC_ALL:-}" ] && [ "${LANG:-}" = "$preferredLocale" ] && [ "${LC_ALL:-}" = "$preferredLocale" ]; then
        log "Locale already configured as $preferredLocale. Skipping configuration."
        return 0
    fi

    if [ "$os_family" = "debian" ]; then
        log "Configuring locale for Debian/Ubuntu system..."
        # Ensure locales package is installed
        if ! dpkg -s locales >/dev/null 2>&1; then
            log "Installing locales package..."
            apt-get update -y >/dev/null 2>&1 && apt-get install -y locales >/dev/null 2>&1 || log "Failed to install locales package"
        fi

        # Check if locale is already enabled in locale.gen
        if [ -f "$preferredLocaleFile" ] && grep -q "^$preferredLocale UTF-8" "$preferredLocaleFile"; then
            log "Locale $preferredLocale already enabled in $preferredLocaleFile"
        else
            log "Enabling $preferredLocale in $preferredLocaleFile..."
            # Uncomment or add the preferred locale in /etc/locale.gen
            sed -i "/^# $preferredLocale UTF-8/s/^# //" "$preferredLocaleFile" 2>/dev/null || true
            if ! grep -q "^$preferredLocale UTF-8" "$preferredLocaleFile"; then
                echo "$preferredLocale UTF-8" >> "$preferredLocaleFile"
            fi
        fi

        # Generate the locale — always attempt if not available
        if locale -a 2>/dev/null | grep -q "^en_US.utf8$"; then
            log "Locale $preferredLocale already generated. Skipping generation."
        else
            log "Generating locale $preferredLocale..."
            locale-gen "$preferredLocale" 2>&1 | systemd-cat -t install.sh || true
            # Fallback: install locales-all if locale-gen didn't produce the locale
            if ! locale -a 2>/dev/null | grep -q "^en_US.utf8$"; then
                log "locale-gen failed, installing locales-all as fallback..."
                apt-get install -y locales-all >/dev/null 2>&1 || log "Failed to install locales-all"
            fi
        fi

        # Check if system-wide locale is already set
        if [ -f /etc/default/locale ] && grep -q "^LANG=$preferredLocale$" /etc/default/locale; then
            log "System-wide locale already set to $preferredLocale. Skipping update."
        else
            log "Setting system-wide locale to $preferredLocale..."
            update-locale LANG=$preferredLocale LC_ALL=$preferredLocale || log "Failed to update system locale"
        fi

    elif [ "$os_family" = "redhat" ]; then
        log "Configuring locale for RedHat/Rocky/AlmaLinux system..."
        # Check if language pack is already installed
        if locale -a 2>/dev/null | grep -q "^$preferredLocale$"; then
            log "Locale $preferredLocale already available. Skipping language pack installation."
        else
            # Install the appropriate language pack for UTF-8 support
            if command -v dnf >/dev/null 2>&1; then
                log "Installing language pack using dnf..."
                dnf install -y glibc-langpack-en >/dev/null 2>&1 || log "Failed to install glibc-langpack-en, continuing..."
            else
                log "Installing glibc-common using yum..."
                yum install -y glibc-common >/dev/null 2>&1 || log "Failed to install glibc-common, continuing..."
            fi
        fi

        # Set locale environment variables (only if not already set)
        if [ "${LANG:-}" != "$preferredLocale" ] || [ "${LC_ALL:-}" != "$preferredLocale" ]; then
            export LANG=$preferredLocale
            export LC_ALL=$preferredLocale
            log "Locale environment variables set to $preferredLocale"
        else
            log "Locale environment variables already set to $preferredLocale"
        fi
    fi

    log "Locale configuration completed"
}

# Cached release lookup shared by preflightBinaryCheck and getCompatibleBinary
# so a fresh install only hits the GitHub API once (unauthenticated requests
# are rate-limited per IP, and the maintenance timer re-runs this script).
release_info=""
download_url=""
chain_asset_urls=""

# Locate the latest release asset for this chain/OS/arch without touching the
# system (no daemon stop, no downloads). Sets release_info, chain_asset_urls,
# and download_url on success.
# Returns: 0 = asset found
#          1 = GitHub API unreachable (network error, rate limit, or 5xx)
#          2 = no binaries exist for this chain at all
#          3 = chain has binaries, but none for this OS flavor/version/arch
findCompatibleBinary() {
    # Reuse a prior successful lookup (e.g. the preflight check just ran)
    if [ -n "$download_url" ]; then
        return 0
    fi

    # Detect OS details for asset selection
    getSystemDetails

    # Download latest release info from GitHub. Use -f so HTTP errors
    # (404/5xx/rate-limit) don't yield a JSON error body we'd then try to
    # grep for asset URLs.
    #
    # The stable channel asks /releases/latest, which by definition never returns
    # a pre-release or draft. The prerelease channel lists recent releases instead
    # (newest first, pre-releases included, drafts never visible without auth).
    # Every release's assets then sit in one stream in that order, so the asset
    # filtering below — which keeps the first match — selects the NEWEST release
    # that has a build for this chain/OS/arch, falling back to older releases
    # (full ones included) when the newest pre-release didn't build this chain.
    local release_api="https://api.github.com/repos/getlynx/Lynx/releases/latest"
    local api_timeout=10
    if [ "$release_channel" = "prerelease" ]; then
        release_api="https://api.github.com/repos/getlynx/Lynx/releases?per_page=10"
        api_timeout=30   # ten releases' worth of asset JSON, not one
        log "Querying GitHub API for the newest ${effective_chain} release, pre-releases included (--prerelease)..."
    else
        log "Querying GitHub API for latest ${effective_chain} release..."
    fi
    if ! release_info=$(curl -sfL --max-time "$api_timeout" --retry 2 "$release_api"); then
        log "Failed to fetch release information from GitHub API (network error, rate limit, or 5xx)."
        return 1
    fi
    if [ "$release_channel" = "prerelease" ]; then
        log "Pre-release channel is on for ${effective_chain}. Return to full releases with: --chain=${chain_lower} --stable"
    fi
    if [ -z "$release_info" ]; then
        log "GitHub API returned an empty response for the latest release."
        return 1
    fi
    # Detect architecture
    ARCH="$(uname -m)"
    log "Searching for compatible binary for $os_name $os_version ($ARCH)..."

    # Keep only this chain's CLI assets. Release filenames follow
    # <date>.<Chain>.CLI.<version>.<OS>.<osversion>.<ARCH>.zip, so match the
    # ".<chain>.CLI." segment of the filename. Matching the whole URL would
    # let a default Lynx install pick up another chain's build, because every
    # asset URL contains "lynx" in the repository path.
    chain_asset_urls=$(echo "$release_info" | grep "browser_download_url" | grep -iE "\\.${chain_lower}\\.CLI\\." || true)
    if [ -z "$chain_asset_urls" ]; then
        log "No binary found for chain '$chain_lower'. This chain may not have been built yet. For assistance, please visit our Discord server: https://discord.gg/6jUaNeV2Uy"
        return 2
    fi

    # Select the correct asset based on OS family, version, and architecture
    local arch_token="amd"
    if [[ "$ARCH" == "aarch64" || "$ARCH" == arm* ]]; then
        arch_token="arm"
    fi
    if [ "$os_family" = "debian" ]; then
        download_url=$(echo "$chain_asset_urls" | \
            grep -iE "debian|ubuntu" | \
            grep -i "\\.$os_version\\." | \
            grep -iE "\\.zip" | \
            grep -iE "\\.$arch_token\\." | \
            head -n 1 | \
            cut -d '"' -f 4)
    elif [ "$os_family" = "redhat" ]; then
        download_url=$(echo "$chain_asset_urls" | \
            grep -iE "rhel|centos|fedora|redhat|rocky|almalinux|ol" | \
            grep -i "\\.$os_major_version\\." | \
            grep -iE "\\.zip" | \
            grep -iE "\\.$arch_token\\." | \
            head -n 1 | \
            cut -d '"' -f 4)
    else
        log "Unsupported OS family for binary selection: $os_family"
    fi
    if [ -z "$download_url" ]; then
        log "No suitable ${effective_chain} binary found for $os_name $os_version ($ARCH)."
        return 3
    fi
    return 0
}

# Human-readable list of OS builds available for this chain, derived from the
# release asset filenames (e.g. "Debian 12 (AMD)"). Used by failure notices so
# the user can choose a supported OS without digging through GitHub releases.
listAvailableBuilds() {
    echo "$chain_asset_urls" | \
        sed -nE 's/.*\.CLI\.v[0-9.]+\.(.+)\.(AMD|ARM)\.zip.*/\1 (\2)/p' | \
        sed 's/\./ /' | \
        LC_ALL=C sort -u
}

# Verify a compatible binary exists BEFORE the installer mutates the system
# (patch timers, bashrc aliases, chain registry, packages, swap, services).
# Fresh installs run interactively via 'bash <(curl ...)', so the notice goes
# to the terminal — journal-only logging is invisible there. On failure the
# script aborts cleanly and lets the user decide the path forward (provision
# a different OS version, wait for a build, etc.) instead of leaving
# half-installed timers retrying forever.
preflightBinaryCheck() {
    local rc=0
    findCompatibleBinary || rc=$?
    case $rc in
        0)
            log "Preflight: compatible binary found: $(basename "$download_url")"
            return 0
            ;;
        1)
            echo ""
            echo "  Unable to reach the GitHub API to look up the latest ${effective_chain} release."
            echo "  This is usually a temporary network problem or a GitHub rate limit — it"
            echo "  does NOT mean this OS is unsupported. Please try again in a few minutes."
            ;;
        2)
            echo ""
            echo "  No '${effective_chain}' binaries were found in the latest release. This chain"
            echo "  may not have been built yet. For assistance, please visit our Discord"
            echo "  server: https://discord.gg/6jUaNeV2Uy"
            ;;
        *)
            echo ""
            echo "  No ${effective_chain} binary is available for this system:"
            echo ""
            echo "      Detected: $os_name $os_version ($ARCH)"
            echo ""
            echo "  ${effective_chain} builds are currently available for:"
            echo ""
            listAvailableBuilds | sed 's/^/      /'
            echo ""
            echo "  To run ${effective_chain}, provision a system with one of the OS versions"
            echo "  listed above, or watch for new builds at:"
            echo "  https://github.com/getlynx/Lynx/releases"
            ;;
    esac
    echo ""
    echo "  No changes were made to this system. Installation aborted."
    echo ""
    log "Preflight binary check failed (status $rc). Installation aborted before any system changes."
    # Undo the only side effects that precede this check: the empty data
    # directory and its compatibility symlink created at script start. rmdir
    # refuses to remove a non-empty directory, so existing data is safe.
    rmdir "$WorkingDirectory" 2>/dev/null && rm -f "/root/.${chain_lower}" || true
    exit 1
}

# Download the most recent compatible binary from GitHub Releases
getCompatibleBinary() {

    # Locate the release asset before stopping anything, so a failed lookup
    # (network error, or a new release that dropped builds for this OS)
    # never leaves a healthy daemon stopped.
    if ! findCompatibleBinary; then
        return 1
    fi

    # Gracefully stop daemon if running
    if systemctl is-active --quiet $service_name; then
        log "Stopping $service_name..."
        systemctl stop $service_name || log "Failed to stop $service_name. Continuing with update."
    fi
    local filename=$(basename "$download_url")
    local archive="/root/$filename"
    log "Downloading $filename to /root..."
    # --no-cache defeats GitHub's asset CDN serving a stale copy when a release
    # asset is re-uploaded under the exact same filename.
    if ! wget -q --no-cache -O "$archive" "$download_url"; then
        log "Failed to download $filename from $download_url"
        rm -f "$archive"
        return 1
    fi
    if [ ! -s "$archive" ]; then
        log "Downloaded $filename is empty; aborting install/update."
        rm -f "$archive"
        return 1
    fi
    # Verify the archive actually contains the three binaries we expect
    # before touching /usr/local/bin. Catches partial downloads and
    # misnamed release assets early.
    if ! unzip -l "$archive" "$daemon_name" "$cli_name" "$tx_name" >/dev/null 2>&1; then
        log "Archive $filename is missing one of: $daemon_name, $cli_name, $tx_name. Aborting."
        rm -f "$archive"
        return 1
    fi
    # The wallet and util tools are extracted only when the archive has them, so
    # releases published before compile.sh packed them still install. A tool missing
    # from this archive also has any earlier copy removed: these binaries are built
    # for one release, and a leftover from another (after a rollback to an older
    # release, say) should not sit next to a daemon it was not built with.
    local optional_bins=() bin
    for bin in "$wallet_name" "$util_name"; do
        if unzip -l "$archive" "$bin" >/dev/null 2>&1; then
            optional_bins+=("$bin")
        elif [ -e "/usr/local/bin/$bin" ]; then
            log "$filename has no $bin; removing the copy left in /usr/local/bin by an earlier release."
            rm -f "/usr/local/bin/$bin"
        fi
    done
    log "Extracting binaries to /usr/local/bin..."
    if ! unzip -o "$archive" "$daemon_name" "$cli_name" "$tx_name" "${optional_bins[@]}" -d /usr/local/bin >/dev/null 2>&1; then
        log "Failed to extract binaries from $filename"
        rm -f "$archive"
        return 1
    fi
    log "Cleaning up downloaded archive..."
    rm -f "$archive"
    log "Setting permissions for binaries..."
    if ! chmod 755 "/usr/local/bin/$daemon_name" "/usr/local/bin/$cli_name" "/usr/local/bin/$tx_name" "${optional_bins[@]/#//usr/local/bin/}"; then
        log "Failed to set permissions on extracted binaries"
        return 1
    fi
    # Restart the service if it exists
    if [ -f "/etc/systemd/system/$service_name" ]; then
        log "Restarting $service_name..."
        systemctl restart --no-block $service_name || log "Failed to restart $service_name"
    else
        log "Service $service_name not yet created. Skipping restart."
    fi
    log "${effective_chain} has been updated to the latest release."
}

# Create systemd unit file for the chain daemon
createDaemonServiceUnit() {
    if [ ! -f /etc/systemd/system/$service_name ] || [ "$rebuild_mode" = "rebuild" ]; then
        log "Creating /etc/systemd/system/$service_name systemd unit file."
        cat <<EOF > /etc/systemd/system/$service_name
[Unit]
Description=${effective_chain} Cryptocurrency Daemon
Documentation=https://docs.getlynx.io/
After=network.target network-online.target
Wants=network-online.target
# Give up after 30 failed starts within 3 hours (about 2.5 hours of
# back-to-back failures at RestartSec=300).
StartLimitIntervalSec=3h
StartLimitBurst=30

[Service]
Type=forking
ExecStartPre=/bin/mkdir -p $WorkingDirectory
ExecStartPre=/bin/chown root:root $WorkingDirectory
# Staggered startup: all chain daemons on this host share one lock, so only
# one is in its startup phase (block index load, verification) at a time.
# -daemonwait keeps the launching process alive until initialization is
# finished, and flock releases the lock when it exits. -o keeps the
# backgrounded daemon from inheriting (and holding) the lock. Waiting order
# between chains is arbitrary.
ExecStart=/usr/bin/flock -o /run/spark-startup.lock /usr/local/bin/$daemon_name -datadir=$WorkingDirectory -daemonwait
ExecStop=/usr/local/bin/$cli_name -datadir=$WorkingDirectory stop
PIDFile=$WorkingDirectory/bitcoind.pid
Restart=on-failure
RestartSec=300
User=root
# Covers time waiting for the startup lock plus this daemon's own startup.
# A timeout kills the attempt and counts as a failure (retried after
# RestartSec).
TimeoutStartSec=4h
TimeoutStopSec=60
WorkingDirectory=$WorkingDirectory

# Security settings
NoNewPrivileges=true
PrivateTmp=true
ProtectSystem=full
ProtectHome=true

[Install]
WantedBy=multi-user.target
EOF
        systemctl daemon-reload 2>/dev/null
        log "/etc/systemd/system/$service_name created and systemd reloaded."
    else
        # Only log if system has been running for 6 hours or less
        if [ "$uptime_seconds" -le "$log_threshold_seconds" ]; then
            log "/etc/systemd/system/$service_name already exists. Skipping creation."
        fi
    fi
}

# Check if daemon service is running, and start if not
startDaemon() {
    # First verify the binary exists
    if [ ! -f "/usr/local/bin/$daemon_name" ]; then
        log "ERROR: Cannot start service - $daemon_name binary not found at /usr/local/bin/$daemon_name"
        log "Attempting to reinstall binary..."

        # Download the most recent compatible binary from GitHub Releases
        getCompatibleBinary || true

        if [ ! -f "/usr/local/bin/$daemon_name" ]; then
            log "ERROR: Binary installation failed. Cannot start service."
            return 1
        fi
    fi

    if pgrep -x "$daemon_name" >/dev/null; then
        # Only log if system has been running for 6 hours or less
        if [ "$uptime_seconds" -le "$log_threshold_seconds" ]; then
            log "${effective_chain} daemon is already running."
        fi
        return
    else
        log "${effective_chain} daemon is not running. Attempting to start."
        systemctl enable $service_name >/dev/null 2>&1
        sleep 5
        systemctl start --no-block $service_name 2>/dev/null
        log "${effective_chain} daemon started."
        if [ -f /etc/rc.local ]; then
            log "Disabling rc.local to prevent future install.sh downloads"
            chmod -x /etc/rc.local
        fi
    fi
}

# Create a one-shot service with two timers for patch_firewall.sh:
#   1. A fast-poll timer (every 5 sec) that self-disables once the daemon is ready
#   2. A maintenance timer (every 6 hours) that keeps firewall rules correct permanently
patchFirewall() {
    local service_unit="${chain_lower}-patch-firewall.service"
    local timer_unit="${chain_lower}-patch-firewall.timer"
    local maint_timer_unit="${chain_lower}-patch-firewall-maint.timer"

    # Create the systemd service unit (fetches and runs patch_firewall.sh remotely)
    cat <<EOF > /etc/systemd/system/$service_unit
[Unit]
Description=Apply ${effective_chain} firewall rules
After=network.target

[Service]
Type=oneshot
ExecStart=/bin/bash -c 'curl -sfL $SCRIPT_BASE_URL/patch_firewall.sh | bash -s'
Environment=CLI_PATH=/usr/local/bin/$cli_name
Environment=DATADIR=$WorkingDirectory
Environment=CHAIN_NAME=$effective_chain
Environment=CHAIN_LOWER=$chain_lower
Environment=TIMER_UNIT=$timer_unit
StandardOutput=journal
StandardError=journal
EOF

    # Fast-poll timer: runs every 5 sec until firewall is applied, then self-disables
    cat <<EOF > /etc/systemd/system/$timer_unit
[Unit]
Description=Run ${chain_lower}-patch-firewall every 5 seconds until complete

[Timer]
OnBootSec=4sec
OnUnitActiveSec=5sec
AccuracySec=5sec
Unit=$service_unit
Persistent=false

[Install]
WantedBy=timers.target
EOF

    # Maintenance timer: reapplies firewall rules every 6 hours and after reboot
    cat <<EOF > /etc/systemd/system/$maint_timer_unit
[Unit]
Description=Reapply ${chain_lower}-patch-firewall every 6 hours

[Timer]
OnBootSec=5min
OnUnitActiveSec=6h
Unit=$service_unit
Persistent=true

[Install]
WantedBy=timers.target
EOF

    systemctl daemon-reload 2>/dev/null
    systemctl enable "$timer_unit" >/dev/null 2>&1
    systemctl start "$timer_unit" 2>/dev/null
    systemctl enable "$maint_timer_unit" >/dev/null 2>&1
    systemctl start "$maint_timer_unit" 2>/dev/null
    log "Created and started $timer_unit and $maint_timer_unit for firewall rules."
}

# Configure defaultSSH keys
createAuthorizedKeyDefaults() {

    # Ensure /root/.ssh and authorized_keys exist, add default keys if missing
    SSH_DIR="/root/.ssh"
    AUTH_KEYS="${SSH_DIR}/authorized_keys"
    log "Ensuring SSH directory and authorized_keys file exist..."
    mkdir -p "$SSH_DIR" && chmod 700 "$SSH_DIR" || log "Failed to create or set permissions on $SSH_DIR"
    # Add default SSH keys if not already present
    if [ ! -f "$AUTH_KEYS" ] || ! grep -q 'benjamin@lynx.local' "$AUTH_KEYS"; then
        cat <<'EOF' >> "$AUTH_KEYS"
# Sample SSH public key (replace with your own and remove the # to enable)
# ssh-rsa AAAAB3NzaC1yc2EAAAADAQABAAACAQCcXZL7RcgCCrfyNohpemCZbu2oiGyu22kzcWHZZl8P4xLRgiO/1dbLlpg19G+YqxW7bSC2JHCwvqGlIb+aJeD7LbXWbracU2FH4I2k42jj7D+JWoxrJqh9zZ9GBQ8GT2ObIYxbk7tqh9wujLTEIfHr9zoE3Hnt8DaXZs/yu8EVI6EM+7lp1b3Fp/NNQQsrxgjWLj0KrvL40lfY6VukZ4nCXVQTkYuHOSRiPTx7SgcUGNS0hwOOt0IiYruL6JVKq+Y4hLk9U8tir5UUTXhcF+8e6zR1gvvvT6FP6J50z+G/l9Q/iQHwMIgoaxzNJ0JO4zk8ZXs4R0GJAql5UV2ezDnOpUAKtmz+jPmRKxhp5IngBUtgHYCni97nP6Jp0rKf9kAlQyEKf+0n21otCSPo0a1SOE+L1cqZbetdbXcbXvimc+m+j7Xn41B+ukPdIsDqlKjBCuvUXoYTWQTcgKCGU/dQ9tvvUWFM4quH9ORADqS7kbdBKegVvU3J67bNYd7bR25MytVEZ91V2nnNLydwP+29kWt/hqleUUpgBs+q9DkCI34yxv1CkZqvPlGvcDMpjBsL/DGy10xjmOSo5LRZQW67FqZ5aMVz2d4KLyykTwtUSgYqJ+eH4Gdmsfg/5gZimL8SjXC9eF+RV/n8aw8oVUJdhGsYxo3SYZaGbB6Nb92lew== benjamin@getlynx.local

EOF
        log "Added default SSH public keys to $AUTH_KEYS."
    fi

    # Configure SSH daemon to allow public key authentication
    log "Configuring SSH daemon for public key authentication..."
    SSH_CONFIG="/etc/ssh/sshd_config"

    # Backup original config if it doesn't exist
    if [ ! -f "${SSH_CONFIG}.backup" ]; then
        cp "$SSH_CONFIG" "${SSH_CONFIG}.backup" || log "Failed to backup SSH config"
    fi

    # Enable public key authentication
    if ! grep -q "^PubkeyAuthentication yes" "$SSH_CONFIG"; then
        # Add or update PubkeyAuthentication setting
        if grep -q "^#PubkeyAuthentication" "$SSH_CONFIG"; then
            sed -i 's/^#PubkeyAuthentication.*/PubkeyAuthentication yes/' "$SSH_CONFIG" || log "Failed to enable PubkeyAuthentication"
        elif ! grep -q "^PubkeyAuthentication" "$SSH_CONFIG"; then
            echo "PubkeyAuthentication yes" >> "$SSH_CONFIG" || log "Failed to add PubkeyAuthentication setting"
        fi
        log "Enabled public key authentication in SSH config."
    fi

    # Ensure AuthorizedKeysFile is set correctly
    if ! grep -q "^AuthorizedKeysFile" "$SSH_CONFIG"; then
        echo "AuthorizedKeysFile .ssh/authorized_keys" >> "$SSH_CONFIG" || log "Failed to add AuthorizedKeysFile setting"
        log "Added AuthorizedKeysFile setting to SSH config."
    fi

    # Restart SSH daemon to apply changes
    log "Restarting SSH daemon to apply configuration changes..."
    if systemctl restart sshd 2>/dev/null || systemctl restart ssh 2>/dev/null; then
        log "SSH daemon restarted successfully."
    else
        log "Failed to restart SSH daemon"
    fi
}

# Check if blockchain has completed syncing
isBlockchainSyncComplete() {
    # Skip sync check if the service hasn't been created yet (fresh install)
    if [ ! -f "/etc/systemd/system/$service_name" ]; then
        log "Service $service_name not yet created. Continuing with installation."
        return 0
    fi

    # Check if cli binary is available
    if [ ! -f "/usr/local/bin/$cli_name" ]; then
        log "ERROR: $cli_name binary not found. Cannot check sync status."
        log "Will continue to install and configure services."
        return 0
    fi

    # Get blockchain sync status
    SYNC_STATUS=$(/usr/local/bin/$cli_name -datadir=$WorkingDirectory getblockchaininfo 2>/dev/null | grep -o '"initialblockdownload":[^,}]*' | sed 's/.*://' | tr -d '"' | xargs)

    # If sync is complete (false), stop and disable timer
    if [ "$SYNC_STATUS" = "false" ]; then
        log "Blockchain sync complete. Stopping and disabling ${chain_lower}-install.timer."
        systemctl stop ${chain_lower}-install.timer 2>/dev/null || true
        systemctl disable ${chain_lower}-install.timer 2>/dev/null || true
        if [ -f /etc/rc.local ]; then
            log "Disabling rc.local to prevent future install.sh downloads"
            chmod -x /etc/rc.local
        fi
        # During a rebuild or fresh install, continue to update services/timers/aliases
        if [ "$rebuild_mode" = "rebuild" ] || [ "$update_mode" != "update" ]; then
            return 0
        fi
        exit 0
    fi

    # If still syncing, leave the daemon alone; restarting only discards progress.
    if [ -n "$SYNC_STATUS" ] && [ "$SYNC_STATUS" != "null" ]; then
        log "Blockchain still syncing (initialblockdownload: $SYNC_STATUS). Leaving ${effective_chain} daemon running."
    else
        log "Daemon not ready or RPC call failed. Will try again next time."
    fi

    # During a rebuild or fresh install, continue to update services/timers/aliases
    if [ "$rebuild_mode" = "rebuild" ] || [ "$update_mode" != "update" ]; then
        return 0
    fi
    exit 0
}

# Auto-detect mode: if no explicit mode was given, check whether the service
# already exists.  If it does, treat this as an update; otherwise do a full install.
if [[ -z "$update_mode" ]] && [[ -z "$rebuild_mode" ]] && systemctl list-unit-files "$service_name" &>/dev/null && systemctl list-unit-files "$service_name" | grep -q "$service_name"; then
    update_mode="update"
fi

# Check if running as root
isRootUser

# Preflight (fresh installs only): confirm a compatible binary exists before
# any system mutation. A failed check prints a notice on the terminal and
# aborts, instead of leaving orphaned timers, aliases, and services behind.
# Update and rebuild modes run on systems with a working daemon, where
# getCompatibleBinary handles a missing asset gracefully on its own.
if [[ -z "$update_mode" ]] && [[ -z "$rebuild_mode" ]]; then
    preflightBinaryCheck
fi

# Ensure patch timers are in place (runs in all modes).
# Firewall setup is skipped on shared hosts (--shared-host) to avoid colliding
# with an existing host firewall or the ports used by pre-existing services
# (e.g. a web server on 80/443).
if [ "$skip_hardening" != "yes" ]; then
    patchFirewall
fi

# If running in update mode, run only the update process
if [[ "$update_mode" == "update" ]]; then

    # Self-update: save the latest script to disk so future timer runs use it
    refreshInstallerFromCDN

    # Ensure chain registry and selector are up to date
    registerChainAndInstallSelector

    # Explicit user-initiated update (upd / `update`): always fetch and
    # overwrite the binary regardless of sync state. This runs BEFORE the sync
    # check, which otherwise exits early on a synced (or syncing) node and never
    # reaches the download. getCompatibleBinary stops the daemon, unzip -o
    # overwrites the existing binary, then restarts the service.
    if [ "$force_update" = "yes" ]; then
        if ! getCompatibleBinary; then
            log "Binary download failed. Exiting."
            exit 1
        fi
        exit 0
    fi

    # Ensure the daemon is running immediately (e.g. after a reboot)
    # before starting slow operations like package updates.
    if [ -f "/etc/systemd/system/$service_name" ] && ! systemctl is-active --quiet "$service_name" && ! systemctl is-activating --quiet "$service_name" 2>/dev/null; then
        log "Enabling and starting $service_name..."
        systemctl enable "$service_name" >/dev/null 2>&1
        systemctl start --no-block "$service_name"
    fi

    # Check sync status — if synced, disable the timer and exit.
    # If still syncing, exit early and leave the daemon running undisturbed.
    isBlockchainSyncComplete

    # Detect OS details early so they're available for all functions
    getSystemDetails

    # Update and upgrade system packages, install required tools
    packageInstallAndUpdate

    # Set the timezone to America/New_York
    setTimeZone

    # Download the most recent compatible binary from GitHub Releases
    if ! getCompatibleBinary; then
        log "Binary download failed. Exiting."
        exit 1
    fi

    exit 0
fi

# Rebuild confirmation prompt
if [ "$rebuild_mode" = "rebuild" ]; then
    echo ""
    echo "  This will update the following components:"
    echo "    - Shell aliases and help screen"
    echo "    - Firewall scripts and rules"
    echo "    - Systemd service files and timers"
    echo "    - System packages"
    echo ""
    echo "  This will NOT touch:"
    echo "    - Blockchain data"
    echo "    - Wallet files"
    echo "    - Daemon binary"
    echo ""
    read -t 300 -p "  Proceed with update? (y/N): " confirm || confirm="N"
    echo ""
    if [[ ! "$confirm" =~ ^[Yy]$ ]]; then
        echo "  Update cancelled."
        exit 0
    fi
    echo ""
fi

# Self-install: always save the latest script to disk for the systemd timer.
# When run via 'bash <(curl ...)', the script is not saved to disk automatically.
# Downloading to a temp file first avoids corrupting the running process, and
# refreshInstallerFromCDN verifies the payload before replacing the live copy.
refreshInstallerFromCDN

# Add useful aliases and MOTD to /root/.bashrc (runs every time to pick up updates)
addAliasesToBashrcFile

# Register chain in /etc/spark/chains.conf and install chain selector + helper
registerChainAndInstallSelector

# Clean up multiple consecutive empty lines in bashrc
truncateFileSpace

# Check if blockchain has completed syncing
isBlockchainSyncComplete

# Detect OS details early so they're available for all functions
getSystemDetails

# Configure system locale for UTF-8 support
configureLocale

# Update and upgrade system packages, install required tools
packageInstallAndUpdate

# Set the timezone to America/New_York
setTimeZone

# Download the most recent compatible binary from GitHub Releases
# This must happen before creating services that depend on the binary
if ! getCompatibleBinary; then
    echo ""
    echo "  Binary download failed. Cannot proceed with installation."
    echo "  Check the install log with: journalctl -t install.sh -n 50"
    echo ""
    log "Binary download failed. Cannot proceed with installation."
    exit 1
fi

# Create install.service and install.timer if not present
createInstallServiceUnit

# Install wallet backup script and timer via patch-based one-shot services
patchWalletBackup

# Set up swap expansion patch (runs after boot via systemd timer)
patchSwap

# Configure default SSH keys. Skipped on shared hosts (--shared-host) so the
# installer leaves the existing SSH/user configuration and sshd untouched
# (no authorized_keys changes, no sshd_config edits, no SSH daemon restart).
if [ "$skip_hardening" != "yes" ]; then
    createAuthorizedKeyDefaults
fi

# Create {chain}.service systemd unit file
createDaemonServiceUnit

# Check if {chain} service is running, and start if not
startDaemon

# Display completion message and log out the user so a fresh login
# sources .bashrc and loads all aliases/MOTD automatically.
if [ "$rebuild_mode" = "rebuild" ]; then
    echo ""
    echo "  ${effective_chain} node rebuild complete!"
    echo "  Updated: aliases, firewall rules, service files, and timers."
    echo ""
    echo "  To load the updated console, run:  exec bash --login"
    echo "  This is a one-time step. Future logins will load the console automatically."
    echo ""
    log "Rebuild complete for ${effective_chain}."
else
    echo ""
    echo "  ${effective_chain} node installation complete!"
    echo "  The daemon is starting and will begin syncing the blockchain."
    echo ""
    echo "  To load the Spark console, run:  exec bash --login"
    echo "  This is a one-time step. Future logins will load the console automatically."
    echo ""
    log "Installation complete for ${effective_chain}."
fi

# Start the install timer now that the interactive installation is complete.
# This is deferred from createInstallServiceUnit to avoid a race condition
# where the timer-triggered install.sh runs in parallel with the interactive
# install, causing silent failures under set -euo pipefail.
install_timer="${chain_lower}-install.timer"
if systemctl is-enabled "$install_timer" >/dev/null 2>&1 && ! systemctl is-active "$install_timer" >/dev/null 2>&1; then
    systemctl start "$install_timer" 2>/dev/null || true
    log "Started $install_timer for ongoing maintenance."
fi