"""stage_release.py: the release folder (what the release zip holds), from a build folder and the repo, with its
contents list and a check of every file in it (docs/RELEASE_FIRST_RUN.md).

  python -I tools\\release\\stage_release.py OUT_DIR --build BUILD_DIR [--pt-data DIR] [--without-rr]
         [--pt-programs DIR] [--programs-log LOG] [--without-path-tracing] [--dry-run] [--allow-private-text] [--no-zip]

BUILD_DIR is a folder that holds one build as it is played: PDZRestored.exe, its DLLs, NVIDIA's DLLs, pt_programs\\
and pt_data\\ (a play folder such as play_clean or play_fixes, or a build's output folder). Nothing in BUILD_DIR is
changed. Only the files named in this script are taken from it; everything else there (logs, marks, backups, a
developer's or a player's own settings, the game's files) is never copied.

OUT_DIR is created (it must not exist, or must be a folder this script made: RELEASE_CONTENTS.txt in it). The game
files go in later by the player: OUT_DIR\\game\\ (a disc image or the extracted disc, and Title Update 3).
Then, unless --no-zip or --dry-run: PDZRestored-<version>.zip beside OUT_DIR with the files this script placed (in a
folder PDZRestored-<version>); the version is src/pdz_version.h's PDZ_RESTORED_VERSION, which the exe must hold.

What this script REFUSES (the run ends with PROBLEMS and no zip):
  - a pt_data table that holds more than ids and our own values: one of the game's positions, colours or aims, a
    rare_ field, an impact type, a model or asset name, a sentence, a comment below the file's own header;
  - a pt_programs file that is not one of our own compiled programs, or that holds source or debug parts;
  - an NVIDIA DLL that is not NVIDIA's signed production file of the version this release was tested with;
  - NVIDIA source text anywhere (in the exe, a DLL, a program, a table);
  - game files, translated shaders, source files, libraries, pictures, sound, Microsoft runtime DLLs;
  - logs, crash dumps, marks, backups, developer settings, a player's own settings, launchers other than the two;
  - a first name or a folder path of the developer's PC in a text file of ours, and (unless --allow-private-text) in
    the readable text of the exe;
  - any file in OUT_DIR that this script did not place.

--dry-run: a package to look at and to start once, never to publish. The three release blockers that a test build
can still have (the exe holds another version, the tables still hold the game's data, private text in the exe) are
listed instead of ending the run, NOT_FOR_RELEASE.txt is written into OUT_DIR, and no zip is made.
--pt-programs DIR: the compiled programs, if they are not in BUILD\\pt_programs. --programs-log LOG: the proof that the
programs are this exe's (a real run is refused without it; see RELEASE_CHECKLIST).
--without-rr: leave out nvngx_dlssd.dll (the player fetches it; see docs). --without-path-tracing: leave out all
of path tracing's own files (NVIDIA's DLLs, pt_data, pt_programs).
"""
import argparse, hashlib, os, re, shutil, struct, subprocess, sys, zipfile

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(os.path.dirname(HERE))

FROM_BUILD = ["PDZRestored.exe", "rexruntime.dll", "rexgpu-xenos.dll", "dxcompiler.dll", "dxil.dll", "gamecontrollerdb.txt"]
# NVIDIA's files (2.0, path tracing): the signed production files only, unchanged, of the versions the release was
# tested with (DLSS 310.9.16 from NVIDIA's public DLSS repository, lib\Windows_x86_64\rel; Streamline 2.14.16 from
# the public SDK zip, bin\x64). Never the files of a "dev" or "development" folder: those draw notices on screen.
RAY_RECONSTRUCTION = "nvngx_dlssd.dll"
NVIDIA_DLLS = {
    "nvngx_dlssd.dll": "b49435ae346f227feafe7bbe937d88277ea0ee7323975ec06488f377fdb46cee",
    "nvngx_dlssg.dll": "8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7",
    "sl.common.dll": "38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75",
    "sl.dlss_g.dll": "3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f",
    "sl.interposer.dll": "b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf",
    "sl.pcl.dll": "5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770",
    "sl.reflex.dll": "443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122",
}
PT_PROGRAMS, PT_DATA = "pt_programs", "pt_data"
PROGRAMS_LOG_LINE = re.compile(r"(\d+) programs listed, (\d+) read from disk, (\d+) compiled.*?"
                               r"(\d+) of those read came from the build's own pre-compiled programs")
PT_PROGRAM_NAME = re.compile(r"^[0-9a-f]{16}\.dxil$")
PT_PROGRAM_MAGIC = b"PDZPTDX1"
PT_PROGRAM_COUNT = 32  # RELEASE_CHECKLIST: the programs the final exe makes (make_programs_Fri18Dec.sh); 32 since 2.0.3
DXIL_PARTS_REFUSED = {b"ILDB", b"ILDN", b"SRCI", b"STAT", b"PDBI"}  # debug info, names, source text, reflection
FROM_GIT = {  # committed versions (a developer's local edits never go into a release)
    # The player's settings ship as defaults (0.9.2): the exe copies settings\defaults\<file> to settings\<file> only
    # when that is missing (utils.h EnsureSettingsFiles), so unzipping a new version over an old folder keeps the
    # player's own settings and key bindings. settings\hardware.toml / mapping.toml themselves are never in a release.
    "settings/defaults/hardware.toml": "settings/release/hardware.toml",  # the release template, not the developer's own
    "settings/defaults/mapping.toml": "settings/mapping.toml",
    "settings/gamecontrollerdb.txt": "settings/gamecontrollerdb.txt",
    "README.md": "tools/release/README.md",  # the players' README (the repo's README.md is for developers)
    "THIRD_PARTY_NOTICES.md": "THIRD_PARTY_NOTICES.md",
    "LICENSE": "LICENSE",
}  # and every committed file under licenses/ (THIRD_PARTY_NOTICES.md lists them), added in main()
LICENCE_DIR = "licenses"
WRITTEN = {
    "PDZRestored (Safe mode).bat": "@echo off\r\nrem Safe mode: the emulated renderer, locked at 60 fps (no native renderer).\r\n"
                                   "start \"\" /D \"%~dp0\" \"%~dp0PDZRestored.exe\" --pdz_safe_mode=true\r\n",
    "PDZ Restored Settings.bat": "@echo off\r\nrem The settings window, then the game (the same as holding Shift while starting).\r\n"
                                 "start \"\" /D \"%~dp0\" \"%~dp0PDZRestored.exe\" --pdz_settings_open=true\r\n",
    "game/README.txt": "Put your own Perfect Dark Zero files here before the first start:\r\n"
                       "- the disc: a disc image (.iso) of any retail Perfect Dark Zero disc, or its extracted files;\r\n"
                       "- Title Update 3 (any disc's), copied from your own Xbox 360: its file name usually starts\r\n"
                       "  with TU_16L61UJ_. Its extracted files (default.xexp and Pdz\\...) work too.\r\n"
                       "  The US Platinum Hits disc doesn't need Title Update 3, and its map packs are on the disc.\r\n"
                       "PDZ Restored checks them, prepares them once (a few minutes at most) and makes the renderer's\r\n"
                       "shaders from them. You can delete the disc image afterwards; the prepared files are in data\\.\r\n",
    "music/readme.txt": "Put your own MP3 files here. They appear in the multiplayer Music choice (the MUSIC row on the\r\n"
                        "match setup screen). The settings window's Music tab sets their volume, or another folder.\r\n",
}
# Never in a release: game files, translated shaders and their caches, source and build files, Microsoft runtime DLLs.
# (.dxil: only our own compiled path tracing programs in pt_programs\, each one checked; see check_program.)
BANNED_EXT = {".xex", ".xexp", ".pkg", ".iso", ".xiso", ".dxil", ".hlsl", ".hlsli", ".xsh", ".str", ".bin", ".lib", ".pdb",
              ".map", ".h", ".hpp", ".c", ".cpp", ".inl", ".py", ".cmake", ".obj", ".exp", ".ilk",  # source / build files
              ".log", ".dmp", ".zip", ".7z", ".rar", ".pdf",  # logs, crash dumps, archives, manuals
              ".mp3", ".wav", ".flac", ".ogg", ".m4a", ".wma", ".aac", ".xwm",  # music / audio files: never shipped
              ".png", ".jpg", ".jpeg", ".bmp", ".dds", ".tga", ".gif", ".webp"}  # pictures (marks, screenshots)
# The release's only launchers besides the exe: Safe mode and the settings window (the Sabotage / Plant the Flag /
# Protection .bat files in C:\Games are test tools).
LAUNCHERS = {"pdz restored settings.bat", "pdzrestored (safe mode).bat"}
BANNED_NAMES = ("msvcp", "vcruntime", "concrt", "ucrtbase", "api-ms-win", "d3dcompiler", "xinput")
MICROSOFT_OK = {"dxcompiler.dll", "dxil.dll"}
# A developer's working files, whatever folder they are in: settings of the developer tools, the F4 switch list's
# history, backups.
DEVELOPER_NAMES = {"developer.toml", "f4_history.txt", "run_lock.txt", "build_lock.txt", "not_for_release.txt"}
BACKUP_MARK = re.compile(r"\.bak|\.pre_|\.orig$|\.old$|~$|^backup_|^copy of ", re.I)
# The player's own files (made from settings\defaults\ at the first start): a release that held them would replace a
# player's settings and key bindings when unzipped over an older version.
PLAYER_FILES = {os.path.join("settings", "hardware.toml"), os.path.join("settings", "mapping.toml")}
# Folders a start of the game makes in its own folder (a staged folder that was started for a test has them). They
# are never listed and never zipped; the zip is made from the placed files only.
RUN_DIRS = ("data", "logs", "userdata", "native_shaders", "native_cache")
# Built into PDZRestored.exe (cmake/pdz_xenosrecomp.cmake), not separate files: the committed versions must be in it, and
# hold only comment lines and hex / decimal fields (hashes, formats, pipeline state: no code of any kind).
EMBEDDED = ["data/native_bind_list.txt", "data/native_pipeline_list.txt"]
EMBEDDED_CHARS = set(b"0123456789abcdef :;|-")
# NVIDIA source text (RTXDI's and SHaRC's licence forbids passing their source on; only compiled code may ship).
# These are words of their source files' headers and of their interfaces; none of them is in a clean build.
NVIDIA_SOURCE_MARKS = [b"LicenseRef-NvidiaProprietary", b"strictly prohibited", b"RTXDI_", b"RAB_", b"SharcCommon",
                       b"SharcParameters", b"HashGridParameters", b"#include \"Rtxdi", b"#include <Rtxdi"]
# A developer's traces: first names and folders of the PC the release was made on.
# (the two words are written in two pieces each, so that this file does not spell them)
PRIVATE_MARKS = [(re.compile(rb"(?i)da" rb"vid"), "the first name, in any case, inside a longer word too"), (re.compile(rb"\b[Ee]dd" rb"ie\b"), "the user name"),
                 # (C:\Games\PDZRestored is the README's own example of where to unzip: not a developer's folder)
                 (re.compile(rb"[A-Za-z]:[\\/]+Games[\\/]+(PDZ_|PDZRender|PerfectDark|PLAY_|ref_|PC_QUEUE)", re.I),
                  "a developer's C:\\Games folder"),
                 (re.compile(rb"[A-Za-z]:[\\/]+PDZ_", re.I), "a D:\\PDZ_ path"),
                 (re.compile(rb"[A-Za-z]:[\\/]+Users[\\/]", re.I), "a C:\\Users path")]
TEXT_EXT = {".md", ".txt", ".toml", ".bat", ".cmd", ""}

# ---- pt_data: what a shipped table may hold ------------------------------------------------------------------------
# A shipped table holds ids (hex fingerprints) and OUR OWN values. It holds nothing of the game's own data: no
# place, colour, reach or aim of one of its lights, no number of one of its materials, no impact type, no model or
# asset name, no count, no note. The game's own values are read from the running game.
TABLE_OURS = {"added_lamp", "added_lantern"}  # lamps WE added: their place and colour are our own work
TABLE_KEY_REFUSED = re.compile(
    r"^(rare_.*|at|aim|pos|position|place|centre|center|dir|direction|colour|color|cone.*|impact.*|model|name|asset|"
    r"pieces|hits|draws|area|represents|today.*|what|note|notes|comment|.+_source|.+_seen)$")
TABLE_KEY_OURS_ONLY = {"at", "colour", "color", "aim", "dir", "direction", "cone", "cone_cos"}  # allowed in TABLE_OURS
TABLE_VECTOR_OK = {"f0", "roughness", "coat", "window"}  # our own values that are lists of numbers
TABLE_WORD = re.compile(r"^[a-z0-9][a-z0-9-]{0,23}$")  # one plain word of ours: "metal", "non-metal", "off", "lvl10"
TABLE_ID = re.compile(r"^[0-9A-Fa-f]{6,64}$")  # an id or a one-way fingerprint
# A list of one-way 32-bit fingerprints written as one text (a moving light's row: the fingerprints of the small boxes
# round it, key "cells"). No number of the game's is in it; like every fingerprint it can only confirm a guessed place.
TABLE_ID_LIST = re.compile(r"^(?:[0-9A-F]{8}){1,1024}$")
TABLE_ID_LIST_KEYS = {"cells"}
TABLE_WORDS_OURS = {"armour_ordinary"}  # our own words that hold an underscore (extend with care, never with a name)
TABLE_HEADER_MAX = 12  # comment lines at the very top of a table, ours, and nowhere else
# (the name of the script that made the table is fine; a path on the developer's PC, a log or a working note is not)
TABLE_HEADER_REFUSED = re.compile(r"rare_|\baid_|scenegraph|PROPOSED|REVIEW|\.log\b|scripts[\\/]|logs[\\/]|census", re.I)


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def git_show(rel):
    return subprocess.run(["git", "-C", REPO, "show", "HEAD:" + rel], capture_output=True, check=True).stdout


def strip_comment(line):
    """(the line without its comment, the comment or None): a # outside quotes starts a comment."""
    quote = None
    i = 0
    while i < len(line):
        c = line[i]
        if quote:
            if c == "\\" and quote == '"':
                i += 1
            elif c == quote:
                quote = None
        elif c in "\"'":
            quote = c
        elif c == "#":
            return line[:i], line[i:]
        i += 1
    return line, None


def check_table(path):
    """Reasons a pt_data table may not ship (an empty list = it may). Each reason once, with its count and one example."""
    try:
        import tomllib
    except ImportError:  # (Python older than 3.11)
        return ["this check needs Python 3.11 or newer (tomllib)"]
    raw = open(path, "rb").read()
    found = {}

    def add(reason, example):
        n, first = found.get(reason, (0, example))
        found[reason] = (n + 1, first)

    try:
        text = raw.decode("utf-8")
    except UnicodeDecodeError:
        return ["not UTF-8 text"]
    in_header, header_lines = True, 0
    for no, line in enumerate(text.splitlines(), 1):
        body, comment = strip_comment(line)
        if in_header and comment is not None and not body.strip():
            header_lines += 1
            if header_lines > TABLE_HEADER_MAX:
                add("a header of more than %d comment lines" % TABLE_HEADER_MAX, "line %d" % no)
            if TABLE_HEADER_REFUSED.search(comment):
                add("the header names the game's data, a working note or a developer's file", "line %d: %s" % (no, comment[:70]))
            continue
        if body.strip():
            in_header = False
        if comment is not None:
            add("a comment below the header", "line %d: %s" % (no, comment[:70]))
    for mark, what in PRIVATE_MARKS:
        m = mark.search(raw)
        if m:
            add(what, "line %d" % (raw.count(b"\n", 0, m.start()) + 1))
    for mark in NVIDIA_SOURCE_MARKS:
        if raw.find(mark) >= 0:
            add("NVIDIA source text (%s)" % mark.decode("ascii"), "")
    try:
        doc = tomllib.loads(text)
    except Exception as e:  # noqa: BLE001 (any parse error is a reason)
        return ["not valid TOML: %s" % e] + ["%s (%d; %s)" % (r, n, ex) for r, (n, ex) in found.items()]

    def value(table, key, v):
        ours = table in TABLE_OURS
        if isinstance(v, str):
            if not (TABLE_ID.match(v) or TABLE_WORD.match(v) or v in TABLE_WORDS_OURS
                    or (key in TABLE_ID_LIST_KEYS and TABLE_ID_LIST.match(v))):
                add("text that is not an id or one plain word of ours (a name, an impact type or a sentence)",
                    "[%s] %s = \"%s\"" % (table, key, v[:50]))
        elif isinstance(v, list):
            if v and all(isinstance(x, (int, float)) and not isinstance(x, bool) for x in v):
                if len(v) >= 3 and not ours and key not in TABLE_VECTOR_OK:
                    add("a list of three or more numbers (a place, a colour or an aim)", "[%s] %s = %s" % (table, key, v[:4]))
            else:
                for x in v:
                    value(table, key, x)
        elif isinstance(v, dict):
            rows(table + "." + key, v)

    def rows(table, row):
        for key, v in row.items():
            low = key.lower()
            if TABLE_KEY_REFUSED.match(low) and not (table in TABLE_OURS and low in TABLE_KEY_OURS_ONLY):
                add("the field %s (the game's own data, a count or a note)" % key, "[%s]" % table)
                continue
            value(table, key, v)

    for key, v in doc.items():
        if isinstance(v, list) and v and all(isinstance(x, dict) for x in v):
            for row in v:
                rows(key, row)
        elif isinstance(v, dict):
            rows(key, v)
        else:
            if TABLE_KEY_REFUSED.match(key.lower()):
                add("the field %s (the game's own data, a count or a note)" % key, "top of the file")
            else:
                value("", key, v)
    return ["%s (%d; first: %s)" % (r, n, ex) if ex else "%s (%d)" % (r, n) for r, (n, ex) in found.items()]


def check_program(path):
    """Reasons a pt_programs file may not ship: it must be our own wrapper round one DXIL container without source,
    names or debug parts."""
    data = open(path, "rb").read()
    if not data.startswith(PT_PROGRAM_MAGIC):
        return ["not one of our compiled programs (no %s header)" % PT_PROGRAM_MAGIC.decode("ascii")]
    at = data.find(b"DXBC")
    if at < 0 or at > 256 or len(data) < at + 32:
        return ["no DXIL container after our header"]
    total, count = struct.unpack_from("<II", data, at + 24)
    if at + total > len(data) or count > 64:
        return ["a damaged DXIL container"]
    reasons, parts = [], []
    for i in range(count):
        (offset,) = struct.unpack_from("<I", data, at + 32 + 4 * i)
        parts.append(data[at + offset:at + offset + 4])
    refused = [p.decode("ascii", "replace") for p in parts if p in DXIL_PARTS_REFUSED]
    if refused:
        reasons.append("it holds debug or source parts (%s)" % ", ".join(refused))
    if b"DXIL" not in parts:
        reasons.append("no DXIL part")
    for mark in NVIDIA_SOURCE_MARKS:
        if data.find(mark) >= 0:
            reasons.append("NVIDIA source text (%s)" % mark.decode("ascii"))
    for mark, what in PRIVATE_MARKS:
        if mark.search(data):
            reasons.append(what)
    return reasons


def nvidia_signed(path):
    """True / False / None (could not be asked): the file carries a valid signature of NVIDIA Corporation."""
    try:
        r = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command",
                            "$s = Get-AuthenticodeSignature -LiteralPath '%s'; \"$($s.Status)|$($s.SignerCertificate.Subject)\""
                            % path.replace("'", "''")], capture_output=True, text=True, timeout=120)
    except (OSError, subprocess.TimeoutExpired):
        return None
    out = r.stdout.strip()
    if "|" not in out:
        return None
    status, subject = out.split("|", 1)
    return status == "Valid" and "NVIDIA Corporation" in subject


def private_hits(data):
    return [(what, len(mark.findall(data))) for mark, what in PRIVATE_MARKS if mark.search(data)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("out")
    ap.add_argument("--build", required=True, help="the folder that holds the build (a play folder or a build's output)")
    ap.add_argument("--pt-data", help="the folder of the tables to ship, if not BUILD\\pt_data")
    ap.add_argument("--pt-programs", help="the folder of the compiled programs to ship, if not BUILD\\pt_programs")
    ap.add_argument("--programs-log", help="the log of one start of THIS exe with THESE programs beside it, path tracing "
                    "on and no cache of its own: it must say '32 programs listed, 32 read from disk, 0 compiled' and "
                    "that all 32 came from the build's own pre-compiled programs")
    ap.add_argument("--without-rr", action="store_true", help="leave out nvngx_dlssd.dll (the player fetches it)")
    ap.add_argument("--without-path-tracing", action="store_true", help="no NVIDIA DLLs, no pt_data, no pt_programs")
    ap.add_argument("--dry-run", action="store_true", help="a package to look at, never to publish: no zip")
    ap.add_argument("--allow-private-text", action="store_true",
                    help="accept a first name / developer paths in the exe's readable text (they are counted and listed)")
    ap.add_argument("--no-zip", action="store_true", help="the folder only")
    a = ap.parse_args()
    out, build = os.path.abspath(a.out), os.path.abspath(a.build)
    if not os.path.isfile(os.path.join(build, "PDZRestored.exe")):
        sys.exit("no PDZRestored.exe in the build folder: " + build)
    if (out + os.sep).lower().startswith((build + os.sep).lower()):
        sys.exit("OUT_DIR is inside the build folder: choose another place")
    if (os.path.exists(out) and not os.path.exists(os.path.join(out, "RELEASE_CONTENTS.txt"))
            and set(os.listdir(out)) - {"game"}):
        sys.exit("%s exists and wasn't made by this script: not touched" % out)
    os.makedirs(out, exist_ok=True)
    header = subprocess.run(["git", "-C", REPO, "show", "HEAD:src/pdz_version.h"], capture_output=True, check=True,
                            text=True).stdout
    m = re.search(r'#define\s+PDZ_RESTORED_VERSION\s+"([^"]+)"', header)
    if not m:
        sys.exit("no PDZ_RESTORED_VERSION in the committed src/pdz_version.h")
    version = m.group(1)
    problems, blockers, notes, left_out, table_reasons = [], [], [], [], []
    placed = set()  # every file this script wrote into OUT_DIR, as a normalised relative path

    def place(dst, data=None, src=None):
        full = os.path.join(out, dst)
        os.makedirs(os.path.dirname(full) or out, exist_ok=True)
        if src is not None:
            shutil.copy2(src, full)
        else:
            open(full, "wb").write(data)
        placed.add(os.path.normpath(dst).lower())

    for name in FROM_BUILD:
        src = os.path.join(build, name)
        if not os.path.exists(src):
            sys.exit("missing in the build: " + src)
        place(name, src=src)

    # NVIDIA's DLLs: the production files by hash, and NVIDIA's signature.
    if not a.without_path_tracing:
        for name, want in NVIDIA_DLLS.items():
            if name == RAY_RECONSTRUCTION and a.without_rr:
                left_out.append("%s (--without-rr: the player fetches it; path tracing waits for it)" % name)
                continue
            src = os.path.join(build, name)
            if not os.path.exists(src):
                problems.append("missing in the build: " + name)
                continue
            have = sha256(src)
            if have != want:
                problems.append("%s is not NVIDIA's production file this release was tested with (sha256 %s..., "
                                "expected %s...)" % (name, have[:16], want[:16]))
                continue
            signed = nvidia_signed(src)
            if signed is False:
                problems.append("%s: no valid signature of NVIDIA Corporation" % name)
                continue
            if signed is None:
                notes.append("%s: the signature could not be asked on this PC (the hash is NVIDIA's)" % name)
            place(name, src=src)

        # pt_programs: our own compiled programs, made by this exe.
        prog_dir = os.path.abspath(a.pt_programs) if a.pt_programs else os.path.join(build, PT_PROGRAMS)
        programs = sorted(os.listdir(prog_dir)) if os.path.isdir(prog_dir) else []
        good = 0
        for fn in programs:
            src = os.path.join(prog_dir, fn)
            if fn == "_of_build.txt":  # (a test runner's note of which build the folder was copied from)
                left_out.append("%s\\%s (a test runner's note)" % (PT_PROGRAMS, fn))
                continue
            if not os.path.isfile(src) or not PT_PROGRAM_NAME.match(fn):
                problems.append("%s\\%s is not one of the compiled programs (refused)" % (PT_PROGRAMS, fn))
                continue
            reasons = check_program(src)
            if reasons:
                problems.append("%s\\%s refused: %s" % (PT_PROGRAMS, fn, "; ".join(reasons)))
                continue
            place(os.path.join(PT_PROGRAMS, fn), src=src)
            good += 1
        if good != PT_PROGRAM_COUNT:
            problems.append("%s holds %d compiled programs, not %d: make them again from this exe "
                            "(RELEASE_CHECKLIST, make_programs)" % (PT_PROGRAMS, good, PT_PROGRAM_COUNT))

        # The programs must be THIS exe's: their names are keys of the program text, the compile arguments and the two
        # compiler DLLs, and only a start of the game can say whether they fit (Thu 24 Dec: a play folder held the 31
        # programs of an older build; count and format were right, and a new player's first start compiled 28 again).
        proof = None
        if a.programs_log:
            try:
                with open(a.programs_log, "r", encoding="utf-8", errors="replace") as f:
                    log_text = f.read()
                m = None
                for m in PROGRAMS_LOG_LINE.finditer(log_text):
                    pass
                if not m:
                    proof = "--programs-log holds no 'programs listed ... read from disk ... compiled' line"
                elif [int(x) for x in m.groups()] != [PT_PROGRAM_COUNT, PT_PROGRAM_COUNT, 0, PT_PROGRAM_COUNT]:
                    proof = ("--programs-log says %s listed, %s read from disk, %s compiled, %s from the build's own "
                             "programs; it must say %d, %d, 0, %d" % (m.groups() + (PT_PROGRAM_COUNT,) * 3))
                elif os.path.getmtime(a.programs_log) < os.path.getmtime(os.path.join(build, "PDZRestored.exe")):
                    proof = "--programs-log is older than the exe"
            except OSError as e:
                proof = "--programs-log can't be read (%s)" % e
        else:
            proof = ("no proof that the %d programs belong to this exe: start this build once with path tracing on from a "
                     "copy with no cache of its own, and give that log with --programs-log (it must say '32 programs "
                     "listed, 32 read from disk, 0 compiled')" % PT_PROGRAM_COUNT)
        if proof:
            (blockers if a.dry_run else problems).append(proof)

        # pt_data: ids and our own values only.
        data_dir = os.path.abspath(a.pt_data) if a.pt_data else os.path.join(build, PT_DATA)
        tables = sorted(os.listdir(data_dir)) if os.path.isdir(data_dir) else []
        shipped_tables = 0
        for fn in tables:
            src = os.path.join(data_dir, fn)
            if not os.path.isfile(src):
                left_out.append("%s\\%s (a folder)" % (PT_DATA, fn))
                continue
            if not fn.lower().endswith(".toml") or BACKUP_MARK.search(fn):
                left_out.append("%s\\%s (a backup or working file)" % (PT_DATA, fn))
                continue
            reasons = check_table(src)
            if reasons:
                table_reasons.append((fn, reasons))
                text = "%s\\%s holds more than ids and our own values: %s%s" % (
                    PT_DATA, fn, "; ".join(reasons[:2]), " (and %d more kinds)" % (len(reasons) - 2) if len(reasons) > 2 else "")
                if not a.dry_run:
                    problems.append(text)
                    continue
                blockers.append(text)
            place(os.path.join(PT_DATA, fn), src=src)
            shipped_tables += 1
        if not shipped_tables:
            problems.append("no table could be taken from %s (path tracing needs the folder %s)" % (data_dir, PT_DATA))
    else:
        left_out.append("NVIDIA's DLLs, %s, %s (--without-path-tracing)" % (PT_DATA, PT_PROGRAMS))

    licences = subprocess.run(["git", "-C", REPO, "ls-tree", "-r", "--name-only", "HEAD", LICENCE_DIR + "/"],
                              capture_output=True, check=True, text=True).stdout.split("\n")
    licences = [rel for rel in licences if rel]
    if not licences:
        sys.exit("no committed files under %s/" % LICENCE_DIR)
    for dst, rel in list(FROM_GIT.items()) + [(rel, rel) for rel in licences]:
        place(dst, data=git_show(rel))
    for dst, text in WRITTEN.items():
        place(dst, data=text.encode("ascii"))

    # The contents list, and the check. Only files this script placed are listed (game\ and data\ are the player's).
    listed = []
    exe = open(os.path.join(out, "PDZRestored.exe"), "rb").read()
    if exe.find(version.encode("ascii")) < 0:
        (blockers if a.dry_run else problems).append(
            "PDZRestored.exe doesn't hold the version %s (rebuild the exe from the commit that sets it)" % version)
    embedded = []
    for rel in EMBEDDED:
        data = subprocess.run(["git", "-C", REPO, "show", "HEAD:" + rel], capture_output=True).stdout
        if not data:
            problems.append("not committed: " + rel)
            continue
        lines = data.split(b"\n")
        bad = [i + 1 for i, line in enumerate(lines)
               if line and not line.startswith(b"#") and not set(line) <= EMBEDDED_CHARS]
        if bad:
            problems.append("%s: lines %s hold more than hashes and numbers" % (rel, bad[:5]))
        # (the exe holds the file as the build's checkout had it: with either kind of line ending)
        if exe.find(data) < 0 and exe.find(data.replace(b"\r\n", b"\n").replace(b"\n", b"\r\n")) < 0:
            (blockers if a.dry_run else problems).append(
                "PDZRestored.exe doesn't hold the committed %s (rebuild the exe from this commit)" % rel)
        rows = sum(1 for line in lines if line and not line.startswith(b"#"))
        embedded.append((rel, rows, len(data), hashlib.sha256(data).hexdigest()))
    for root, dirs, files in os.walk(out):
        rel_root = os.path.relpath(root, out)
        top = rel_root.split(os.sep)[0].lower()
        if top in RUN_DIRS:
            notes.append("%s\\ is in the folder (made by a start of the game): not listed, not zipped" % rel_root)
            dirs[:] = []
            continue
        for d in list(dirs):
            if BACKUP_MARK.search(d):
                problems.append("a backup folder: " + os.path.normpath(os.path.join(rel_root, d)))
                dirs.remove(d)
        for fn in sorted(files):
            rel = os.path.normpath(os.path.join(rel_root, fn))
            if rel == "RELEASE_CONTENTS.txt" or (rel.startswith("game" + os.sep) and fn != "README.txt"):
                continue
            low, full = fn.lower(), os.path.join(root, fn)
            ext = os.path.splitext(low)[1]
            if rel.lower() not in placed:
                if low == "not_for_release.txt":
                    continue  # (a dry run's own mark: handled below)
                problems.append("a file this script did not place (stage into a new folder, or take it out): " + rel)
                continue
            if ext in BANNED_EXT and not (ext == ".dxil" and rel.lower().startswith(PT_PROGRAMS + os.sep)
                                          and PT_PROGRAM_NAME.match(low)):
                problems.append("game file / shader / source / log / picture: " + rel)
            if ext == ".dll" and low not in MICROSOFT_OK and low not in NVIDIA_DLLS and low not in (
                    "rexruntime.dll", "rexgpu-xenos.dll"):
                problems.append("a DLL that is not part of the release: " + rel)
            if ext == ".exe" and low != "pdzrestored.exe":
                problems.append("a program that is not part of the release: " + rel)
            if low.startswith(BANNED_NAMES):
                problems.append("Microsoft runtime file: " + rel)
            if low.endswith((".bat", ".cmd", ".lnk")) and low not in LAUNCHERS:
                problems.append("a launcher that isn't a release one: " + rel)
            if rel.lower() in PLAYER_FILES:
                problems.append("the player's own settings file (it ships as settings\\defaults\\): " + rel)
            if low in DEVELOPER_NAMES or BACKUP_MARK.search(low):
                problems.append("a developer's working file or a backup: " + rel)
            if "mymusic" in rel.lower():
                problems.append("the developer's own music folder: " + rel)
            if re.search(r"users[\\/]|downloads|xbox360", rel.lower()):
                problems.append("a path from the developer's PC: " + rel)
            data = open(full, "rb").read()
            in_licences = rel.lower().startswith(LICENCE_DIR + os.sep)
            if not in_licences:  # (licence texts name NVIDIA's terms in words; they are NVIDIA's own files)
                for mark in NVIDIA_SOURCE_MARKS:
                    if data.find(mark) >= 0:
                        problems.append("NVIDIA source text (%s) in %s" % (mark.decode("ascii"), rel))
            in_tables = rel.lower().startswith(PT_DATA + os.sep)  # (checked by check_table, reported there)
            if ext in TEXT_EXT and not in_licences and not in_tables and low != "gamecontrollerdb.txt":
                for what, n in private_hits(data):
                    problems.append("%s in %s (%d)" % (what, rel, n))
            elif low in ("pdzrestored.exe", "rexruntime.dll", "rexgpu-xenos.dll"):
                hits = private_hits(data)
                if hits:
                    text = "%s's readable text holds %s" % (fn, ", ".join("%s (%d)" % h for h in hits))
                    if a.allow_private_text:
                        notes.append(text + " (accepted: --allow-private-text)")
                    else:
                        (blockers if a.dry_run else problems).append(text)
            listed.append((rel, os.path.getsize(full), hashlib.sha256(data).hexdigest()))
    with open(os.path.join(out, "RELEASE_CONTENTS.txt"), "w", encoding="ascii", newline="\r\n") as f:
        f.write("PDZ Restored %s release contents (stage_release.py). Microsoft files: only %s (DXC "
                "redistributables, see THIRD_PARTY_NOTICES.md). NVIDIA files: only the signed production DLLs named "
                "in THIRD_PARTY_NOTICES.md, unchanged. No game files, no game data, no translated shaders, no NVIDIA "
                "source, no Visual C++ runtime DLLs, no audio files. pt_programs\\ holds this program's own compiled "
                "path tracing programs; pt_data\\ holds ids and this project's own values. Settings ship as "
                "settings\\defaults\\ (the player's own files are made from them at the first start and never "
                "replaced).\n" % (version, " and ".join(sorted(MICROSOFT_OK))))
        f.write("%-44s %12s  %s\n" % ("file", "bytes", "sha256"))
        for rel, size, h in listed:
            f.write("%-44s %12d  %s\n" % (rel, size, h))
        f.write("Built into PDZRestored.exe (hashes, formats and pipeline state only; no game code):\n")
        for rel, rows, size, h in embedded:
            f.write("%-44s %12d  %s  (%d rows)\n" % (rel, size, h, rows))
    for rel, size, h in listed:
        print("%-44s %12d  %s" % (rel, size, h[:16]))
    for rel, rows, size, h in embedded:
        print("%-44s %12d  %s  in the exe, %d rows" % (rel, size, h[:16], rows))
    if left_out:
        backups = [x for x in left_out if x.endswith("(a backup or working file)")]
        others = [x for x in left_out if x not in backups]
        if backups:
            others.append("%d backup or working files of %s (for example %s)" % (len(backups), PT_DATA, backups[0].split(" (")[0]))
        print("LEFT OUT (in the build folder, never copied):\n  " + "\n  ".join(others))
    if notes:
        print("NOTES:\n  " + "\n  ".join(notes))
    flag = os.path.join(out, "NOT_FOR_RELEASE.txt")
    if a.dry_run:
        with open(flag, "w", encoding="ascii", errors="replace", newline="\r\n") as f:
            f.write("A DRY RUN of PDZ Restored %s made by stage_release.py --dry-run. NOT FOR RELEASE: never zip, "
                    "upload or pass on this folder.\n" % version)
            f.write("What a release would be refused for:\n" if blockers else "No release blocker was found.\n")
            for b in blockers:
                f.write("- %s\n" % b)
            if table_reasons:
                f.write("Every reason, table by table:\n")
                for fn, reasons in table_reasons:
                    f.write("%s\n" % fn)
                    for r in reasons:
                        f.write("    %s\n" % r)
        if blockers:
            print("NOT FOR RELEASE (a real run ends here):\n  " + "\n  ".join(blockers))
    elif os.path.exists(flag):
        problems.append("this folder was a dry run (NOT_FOR_RELEASE.txt is in it): stage a release into a new folder")
    if problems:
        print("PROBLEMS:\n  " + "\n  ".join(problems))
        sys.exit(1)
    print("PDZ Restored %s: %d files, %.1f MB; check passed%s" % (
        version, len(listed), sum(s for _, s, _ in listed) / 1e6,
        " (DRY RUN: %d release blocker(s), no zip)" % len(blockers) if a.dry_run else ""))
    if a.no_zip or a.dry_run:
        return
    # The zip: exactly the checked files and the contents list, under one folder.
    folder = "PDZRestored-" + version
    zip_path = os.path.join(os.path.dirname(out), folder + ".zip")
    with zipfile.ZipFile(zip_path, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for rel in [r for r, _, _ in listed] + ["RELEASE_CONTENTS.txt"]:
            z.write(os.path.join(out, rel), folder + "/" + rel.replace(os.sep, "/"))
    with zipfile.ZipFile(zip_path) as z:
        names = z.namelist()
        bad = []
        for n in names:
            base = os.path.basename(n.lower())
            ext = os.path.splitext(base)[1]
            if base.startswith(BANNED_NAMES) or (ext in BANNED_EXT and not (
                    ext == ".dxil" and n.split("/")[-2:-1] == [PT_PROGRAMS] and PT_PROGRAM_NAME.match(base))):
                bad.append(n)
        if bad or z.testzip() is not None:
            sys.exit("zip check failed: %s" % (bad or "a damaged member"))
    print("zip: %s (%d files, %.1f MB)" % (zip_path, len(names), os.path.getsize(zip_path) / 1e6))


if __name__ == "__main__":
    main()
