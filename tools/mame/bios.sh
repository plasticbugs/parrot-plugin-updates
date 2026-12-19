# tools/mame/bios.sh: sourced by the scripts that run MAME. bios_check asks
# MAME, headless, whether it can find the ColecoVision BIOS. It returns 0 if
# it can. If not, it returns 1 and sets bios_why to a few lines that say what
# is missing and what to do. bios_extract OUT copies the BIOS itself to OUT,
# for a model that runs it on the Mac.
#
# MAME names the BIOS coleco.zip: a zip holding one file of 8,192 bytes with
# the CRC 3aa93ef3. MAME's own name for the file is 313_10031-4005_73108a.u2,
# but many sets name it coleco.rom. MAME finds it by its CRC, whatever its
# name, and so does bios_extract. The kit can't include it, so bring your
# own copy. Put coleco.zip in a folder and name the folder in MAME_ROMPATH
# (MAME_ROMPATH=$HOME/mame/roms test/run.sh), or put it in MAME's own rompath
# (its mame.ini, or with no mame.ini, a roms folder in the folder you run
# from).
bios_want='MAME calls the ColecoVision BIOS coleco.zip, a zip holding a file of 8,192 bytes
with the CRC 3aa93ef3 (named 313_10031-4005_73108a.u2 or coleco.rom: MAME goes by the CRC).
The kit can'"'"'t include it: use your own copy.'
bios_crc=3aa93ef3
bios_check() {
    bios_why=
    if ! command -v mame >/dev/null 2>&1; then
        bios_why="mame isn't installed (brew install mame)."
        return 1
    fi
    if SDL_VIDEODRIVER=dummy mame -verifyroms coleco ${MAME_ROMPATH:+-rompath "$MAME_ROMPATH"} \
            -video none -videodriver dummy -window -nomaximize -sound none \
            -nothrottle -skip_gameinfo -seconds_to_run 10 >/dev/null 2>&1; then
        return 0
    fi
    if [ -z "$MAME_ROMPATH" ]; then
        bios_why="MAME can't find the BIOS: MAME_ROMPATH isn't set, and it isn't in MAME's own rompath.
$bios_want
Put coleco.zip in a folder and run with MAME_ROMPATH=/path/to/that/folder."
    else
        case $MAME_ROMPATH in
            *\;*) where="MAME_ROMPATH is $MAME_ROMPATH, and none of its folders has it." ;;
            *) if [ ! -d "$MAME_ROMPATH" ]; then where="MAME_ROMPATH is $MAME_ROMPATH, which isn't a folder."
               elif [ -e "$MAME_ROMPATH/coleco.zip" ] || [ -d "$MAME_ROMPATH/coleco" ]; then
                   where="MAME_ROMPATH is $MAME_ROMPATH. Its coleco.zip is there, but the BIOS isn't in it."
               else where="MAME_ROMPATH is $MAME_ROMPATH, and there's no coleco.zip in it."; fi ;;
        esac
        bios_why="MAME can't find the BIOS. $where
$bios_want"
    fi
    return 1
}

# bios_extract OUT: the BIOS to the file OUT, found by its CRC: CV_BIOS if
# set (the file, or a zip with it), else in coleco.zip (or a coleco folder)
# in each of MAME_ROMPATH's folders (; between them; default roms). 1 if
# none has it.
bios_extract() {
    python3 -I - "$1" "${CV_BIOS:-}" "${MAME_ROMPATH:-roms}" <<'PY'
import os, sys, zipfile, zlib
out, given, rompath = sys.argv[1], sys.argv[2], sys.argv[3]
CRC, SIZE = 0x3AA93EF3, 8192
def save(data):
    with open(out, "wb") as f:
        f.write(data)
    sys.exit(0)
def from_zip(z):
    try:
        with zipfile.ZipFile(z) as zf:
            for i in zf.infolist():
                if i.CRC == CRC and i.file_size == SIZE:
                    save(zf.read(i))
    except zipfile.BadZipFile:
        pass
if given:                       # the BIOS itself, or a zip with it
    if not os.path.isfile(given):
        sys.exit(f"bios_extract: CV_BIOS={given} isn't a file")
    if zipfile.is_zipfile(given):
        from_zip(given)
    else:
        d = open(given, "rb").read()
        if len(d) == SIZE and zlib.crc32(d) == CRC:
            save(d)
    sys.exit(f"bios_extract: CV_BIOS={given} isn't the ColecoVision BIOS (8,192 bytes, CRC 3aa93ef3), or a zip with it")
for folder in rompath.split(";"):
    z = os.path.join(folder, "coleco.zip")
    if os.path.isfile(z):
        from_zip(z)
    d = os.path.join(folder, "coleco")
    if os.path.isdir(d):
        for n in sorted(os.listdir(d)):
            p = os.path.join(d, n)
            if os.path.isfile(p) and os.path.getsize(p) == SIZE:
                b = open(p, "rb").read()
                if zlib.crc32(b) == CRC:
                    save(b)
sys.exit(f"bios_extract: no ColecoVision BIOS (8,192 bytes, CRC 3aa93ef3) in coleco.zip or coleco/ in {rompath}")
PY
}
