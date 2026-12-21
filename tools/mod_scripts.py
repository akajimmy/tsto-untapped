"""mod_scripts.py OVERLAY_DIR -- build the port's modded copies of game packages into an asset overlay.
mod_scripts.py --pictures  -- only write the port's own pictures as a package (mods\\art\\pictures, after a change
to mods\\art; committed).

Reads the game's own packages under work\\assets\\dlc (each a folder with 0 = index, 1 = zip; only read, never
changed), applies the mods below, and writes the modded packages to the same relative paths under OVERLAY_DIR.
The port opens them instead of the game's copies when ARC_ASSET_OVERLAY names OVERLAY_DIR (runtime\\shim_file.cpp
OverlayPath). Generated output: never committed. The mod's own art is in mods\\art (tools\\make_mod_art.py), kept
apart from game assets; it is only packed in here.

Package format (BGrm index, CODE-MAP "Package index"): zip and index entries are in name order; an added file gets
its own index entry at its sorted place; a changed file's size is updated; the zip CRC, entry count, total length and
the trailing CRC32 are rewritten.

Mods:
  zoom bar (Nick's sketch, 2026-12-01): mods\\art\\zoombar.png -> mod_zoombar.rgb added to the scripts package;
    mainhud.mnt gets a layer ZoomBarImage ("g align c c": the image comes from the HUD's resource provider, which the
    port answers with MOD_ZoomBar.rgb, arc_boot HudImageOverride) plus three invisible buttons over its thirds
    (ZoomMinButton, ZoomDefaultButton, ZoomMaxButton), anchored to the screen's top-left corner. Presses are handled
    by the port (arc_boot HudPressOverride). CODE-MAP "UI input" and "Port art on the HUD".
  store sort / filter (placeholders, 2026-12-01): ON / OFF cards in the store's General Settings category
    (storemenu_perm_settings.xml and each language's category list), toggle scripts in miscscripts.xml, the
    variables declared in specialevents.xml. arc_boot StoreBuildOverride reads them. CODE-MAP "Store sort / filter
    controls".
  store settings button (2026-12-02, with --store-settings): the picture (mod_ico_sortfilter.rgb) and script
    (MOD_OpenStoreSettings) for the port's sort-and-filter button in the store's title bar, which opens the store at
    General Settings. See STORE_BUTTON_SCRIPT.
  no winter (2026-12-03, with --no-winter, Nick: "get rid of the snow theme, back to the non-winter springfield"):
    settings_config.xml Snow 1 -> 0 (grass, unfrozen river, green mountain edges, the clear colour: landinfo.xml and
    settings.xml pick them by Settings_Config:Settings:Snow) and dates.xml FLAG_SNOW true -> false (falling snow,
    blizzards: flybys.xml, screeneffects.xml). play.ps1 uses the overlay built with it when settings.ini says
    NoWinter = yes. Winter packs keep only their files with no normal copy; sand is drawn with the dirt sheet it
    wore all winter (sand_as_dirt). The Snow fly-by in specialevents.xml is switched off too (no_snow_flyby).
  store test items (2026-12-07, with --store-test; only ever built into a test overlay under testruns): an object
    set ArcTest_StoreItems with no requirements, listed in the Currency category, holding the kinds of store entry
    the live store never offers any more: an mtxitem, a gameObjectBundle and an entry with a
    VisibilityRequirements child (all three copied from event files of the game's own data), and a locked building
    (TheHungryHun, level 25) with an early-access end date in the future (SeasonWinter_End). For the regression
    cases that compare the store item parser from source with the game's (CODE-MAP "Store test cases").
"""
import glob
import io
import os
import re
import shutil
import struct
import sys
import zipfile
import zlib

from PIL import Image

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
ASSETS = os.path.join(ROOT, "work", "assets")
ART = os.path.join(ROOT, "mods", "art")
NO_WINTER = False
CENSUS_BUTTON = False
# Raised when the script mods themselves change, so an overlay built by an older version is built again once (play.ps1
# compares it with the number in the overlay's mods_version.txt). 2 (2026-12-17): the HUD groups for the sizes.
MODS_VERSION = 2

# The bar (Nick's mockup, 2026-12-03): under the daily missions button at the top right (menu 25, 88 canvas units
# wide: 132 px at the 1.5 px per unit of 2560x1440, run zb1) and exactly as wide, three buttons in a row; anchored
# to the screen's top-right corner like the game's own top-right layers. Was 132 x 44 units at the top left
# (116, 12, 248, 56). The art keeps its 3:1 shape, scaled by the game to the layer.
BAR = (871, 91, 959, 120)
BAR_ANCHOR = (956, 0, 960, 4)
ZOOM_BAR = """\tStartGroup "ZoomBarGroup c"
\tStdLayer "set canvas screen", {0,0,0,0}
\tStdLayer "set anchor position 1 0", {0,0,0,0}
\tStdLayer "ZoomBarAnchor g BSE_GENR_Anchor hide", {AX0,AY0,AX1,AY1}
\tStdLayer "set canvas ZoomBarAnchor", {0,0,0,0}
\tStdLayer "set anchor object ZoomBarAnchor", {0,0,0,0}
\tStdLayer "ZoomBarImage g align c c", {X0,Y0,X1,Y1}
\tStartGroup "ZoomMinButton b"
\t\tStdLayer "set area", {X0,Y0,XA,Y1}
\tEndGroup
\tStartGroup "ZoomDefaultButton b"
\t\tStdLayer "set area", {XA,Y0,XB,Y1}
\tEndGroup
\tStartGroup "ZoomMaxButton b"
\t\tStdLayer "set area", {XB,Y0,X1,Y1}
\tEndGroup
\tEndGroup
"""


# Store sort / filter settings (placeholder controls, 2026-12-01): ON / OFF cards in the store's own Settings
# category (GlobalSettings_Category, where the game keeps its A-Z sort card), built the same way as that card: one
# card per state, shown by a requirement on a script variable, whose script flips the variable with the game's
# setVariable action and reopens the Settings page. arc_boot (StoreBuildOverride, GameVar) reads the variables.
# (variable, card title, ON means the variable is set, icon)
# Titles are text keys; a key the game does not have is shown as written (run st6), so for now they are the text.
# Icons: a card's icon attribute names a standalone image, as the game's ICO_AZ_Sort is ico_az_sort.rgb (96 x 96)
# in a menu package; ours are mods\art\store_icon_*.png (tools\mock_store_icons.py), packed into the scripts
# package as mod_ico_store_*.rgb.
STORE_SETTINGS = [
    # Was MOD_StoreSortOff (ON while 0) until 2026-12-09; Nick: the default order "should be store".
    ("MOD_StoreSortPrice", "Sort by price", True, "price"),
    ("MOD_StoreSortExpensive", "Most expensive first", True, "expensive"),
    ("MOD_StoreHideLocked", "Hide locked items", True, "locked"),
    ("MOD_StoreHideDonuts", "Hide donut items", True, "donuts"),
]


def icon_name(key):
    return "MOD_ICO_Store_" + key.capitalize()


def store_icon_files():
    """The card icons as the game's .rgb, keyed by package file name."""
    out = {}
    for _, _, _, key in STORE_SETTINGS:
        art = os.path.join(ART, "store_icon_%s.png" % key)
        assert os.path.exists(art), "a picture is missing from mods\\art"
        out[icon_name(key).lower() + ".rgb"] = png_to_rgb(art, premultiply=True)
    return out


def mod_specialevents(text):
    """Declare the variables beside the game's own setting variables (a setVariable on an undeclared variable does
    nothing: run st7)."""
    anchor = '<Variable name="AUTOGENERATED_SORT_STOREMENU_ENABLE" value="0"/>'
    i = text.find(anchor)
    assert i > 0 and "MOD_Store" not in text, "specialevents.xml: setting variables not where expected"
    line_start = text.rfind("\n", 0, i) + 1
    indent = text[line_start:i]
    add = "".join('\n%s<Variable name="%s" value="0"/>' % (indent, var) for var, _, _, _ in STORE_SETTINGS)
    return text[:i + len(anchor)] + add + text[i + len(anchor):]


def _card(var, title, state_on, shown_when_set, icon):
    text, colour = ("ON", "0091F6FF") if state_on else ("OFF", "BD2B2BFF")
    req = '<Requirement type="variable" variable="%s"%s />' % (var, "" if shown_when_set else ' not="true"')
    return ('\t\t<ScriptObject name="%s_%s" title="%s" icon="%s" buttonText="%s" buttonColour="%s" '
            'script="MiscScripts:%s_Toggle" infoText="%s">\n\t\t\t<Requirements>\n\t\t\t\t%s\n\t\t\t</Requirements>\n'
            '\t\t</ScriptObject>\n') % (var, text, title, icon, text, colour, var, title, req)


def store_settings_objects():
    out = ""
    for var, title, on_when_set, key in STORE_SETTINGS:
        out += _card(var, title, True, on_when_set, icon_name(key))       # the ON card
        out += _card(var, title, False, not on_when_set, icon_name(key))  # the OFF card
    return out


def store_settings_refs(indent):
    return "".join('%s<ScriptObject name="%s_%s" />\n' % (indent, var, s) for var, _, _, _ in STORE_SETTINGS
                   for s in ("ON", "OFF"))


# Store settings button (Nick, 2026-12-02: a button at the top right of the STORE, beside its camera and gear, that
# opens the store settings page). The button itself is the port's (arc_boot StoreMenuBuildOverride /
# StorePressOverride, the store's X borrowed on the pages that show the camera); its picture is
# mod_ico_sortfilter.rgb (Nick's pick, option C of tools\mock_sort_filter_icons.py) and its press queues this script:
# the game's own focusOnMenuItem action on GlobalSettings_Category, the action the settings cards use to come back to
# the page. (A first version put an A-Z button in the town's top-right event row, a SpecialButtons entry in the
# GlobalVariables event 1999; Nick: not where he asked. Removed. CODE-MAP keeps how that row works.)
STORE_BUTTON_SCRIPT = "MOD_OpenStoreSettings"


def store_button_script():
    # Run by the store title bar's button (arc_boot StorePressOverride), which queues it and leaves the store.
    return ('\t<%s>\n\t\t<Action type="focusOnMenuItem" menuCategory="GlobalSettings_Category" />\n\t</%s>\n'
            ) % (STORE_BUTTON_SCRIPT, STORE_BUTTON_SCRIPT)


def store_settings_scripts():
    out = store_button_script()
    for var, _, _, _ in STORE_SETTINGS:
        out += ('\t<%s_Toggle>\n\t\t<Action type="setVariable" intVariable="%s" intValue="1 - %s" />\n'
                '\t\t<Action type="returnToInGameState" />\n\t\t<Action type="reparseBuildMenu" />\n'
                '\t\t<Action type="focusOnMenuItem" menuCategory="GlobalSettings_Category" />\n\t</%s_Toggle>\n'
                ) % (var, var, var, var)
    return out


def mod_settings_category(text):
    """Add the cards to the GlobalSettings_Category list (base file and each language's autogenerated copy)."""
    end = text.find("</Category>")
    assert end > 0 and "GlobalSettings_Category" in text and "MOD_Store" not in text
    line_start = text.rfind("\n", 0, end) + 1
    indent = text[line_start:end]
    return text[:line_start] + store_settings_refs(indent + ("\t" if "\t" in indent else "  ")) + text[line_start:]


def mod_settings_objects(text):
    end = text.find("</Objects>")
    assert end > 0
    line_start = text.rfind("\n", 0, end) + 1
    return text[:line_start] + store_settings_objects() + text[line_start:]


def mod_miscscripts(text):
    end = text.rfind("</ScriptPackage>")
    assert end > 0 and "MOD_Store" not in text
    return text[:end] + store_settings_scripts() + text[end:]


def switch_off(text, on, off, what):
    """One of the winter switches: off already (the season is over) is as good as switched off here."""
    if text.count(on) == 0 and text.count(off) >= 1:
        print(f"{what}: off already")
        return text
    assert text.count(on) == 1, f"{what} not as expected"
    return text.replace(on, off)


def no_winter_look(text):
    """settings_config.xml: the winter look of the ground, the river and the edges (see the docstring)."""
    return switch_off(text, '<Attribute name="Snow" value="1" />', '<Attribute name="Snow" value="0" />',
                      "settings_config.xml: Snow")


def no_winter_flag(text):
    """dates.xml: falling snow and blizzards."""
    return switch_off(text, '<Flag name="FLAG_SNOW" value="true" />', '<Flag name="FLAG_SNOW" value="false" />',
                      "dates.xml: FLAG_SNOW")


# The Snow fly-by (2026-12-04, Nick: spring mode "i do indeed see snow"): revision r1758174218 ("winter 2026
# snowfall") changed specialevents.xml's FlyBy "Snow" from a winter-variable gate to level 1 + Springfield + MyPad,
# so it plays for everyone, over a fixed 920 x 760 area of the town (FlyByGrid). It does not read FLAG_SNOW. The
# no-winter copy adds a requirement no player meets, so the fly-by never starts.
NO_SNOW_FLYBY = '<Requirement type="level" level="9999" /><!-- port: no winter -->'


def no_snow_flyby(text):
    """Every fly-by of the SeasonWinter event gets the requirement, not only "Snow" (2026-12-04 evening, Nick: "it's
    snowing again"): the event also has FallingSnowHeavy and Blizzard, which its script StartSnowFlyByAtRandomTime
    turns on at random times through the WinterFlyBy variables, once the event's dates have begun."""
    if '<FlyBy name="Snow"' not in text and 'name="SeasonWinter"' not in text:
        print("specialevents.xml: no winter event")
        return text
    assert text.count('<FlyBy name="Snow"') == 1, "specialevents.xml: Snow fly-by not as expected"
    ev = text.find('name="SeasonWinter"')
    assert ev > 0 and text.count('name="SeasonWinter"') == 1, "specialevents.xml: SeasonWinter event not as expected"
    ev_end = text.find("</SpecialEvent>", ev)
    assert ev < text.find('<FlyBy name="Snow"') < ev_end, "specialevents.xml: Snow fly-by is not in SeasonWinter"
    done, pos = 0, ev
    while True:
        start = text.find("<FlyBy name=", pos)
        if start < 0 or start > ev_end:
            break
        end = text.find("</FlyBy>", start)
        req = text.find("<Requirements>", start)
        assert 0 < req < end, "specialevents.xml: a SeasonWinter fly-by has no Requirements"
        at = req + len("<Requirements>")
        line_start = text.rfind("\n", 0, req) + 1
        indent = text[line_start:req] + ("\t" if "\t" in text[line_start:req] else "  ")
        add = "\n" + indent + NO_SNOW_FLYBY
        text = text[:at] + add + text[at:]
        ev_end += len(add)
        pos = end + len(add)
        done += 1
    assert done >= 1
    return text


# The snowy buildings, decorations, construction sites, ground pieces and sand road (2026-12-03, run nw1: with only
# the two switches the ground was grass but the roofs were snowy). They are separate packs (dlc\WinterEA,
# WinterGround, SeasonWinter, in the DLC index with no season data) whose files have the same names as the normal
# art in other packs and win over them. Their overlay copies keep only the files no other pack has (12 of 9,990:
# a few winter-only pictures), so the normal art is used for the rest.
# Run nw2: with those filtered most buildings were normal, but others fell back to the events' own snow packs
# (XMAS2023BuildDecoGameSnow, tutorialsnowgame, HotDiggityDohBuildDecoGameSnow ...). Any pack whose name has
# "snow" counts as a winter pack too.
WINTER_PACK_DIRS = ("WinterEA", "WinterGround", "SeasonWinter")


def is_winter_pack(rel):
    parts = rel.split(os.sep)
    # Christmas road tiles too (2026-12-03): XMAS2017_RiverRoadTiles_LTD carries a dirt road sheet with snowy edges
    # that overrode Wild West's grass-edged one. Only the road-tile packs: the other XMAS packs hold ordinary
    # buildings and characters.
    xmas_roads = "xmas" in parts[0].lower() and "riverroadtiles" in parts[-1].lower()
    return parts[0] in WINTER_PACK_DIRS or "snow" in parts[-1].lower() or xmas_roads


# Sand drawn as dirt (2026-12-03, Nick: "spring mode is missing the dirt graphic"): all winter, SeasonWinter's
# sand sheet is a dirt sheet (the same tiles as XMAS2017's snowy dirt road sheet), so sand tiles a player laid
# looked like dirt. Without it the game's real sand shows, light tan. The no-winter overlay draws sand with the
# grass-edged Wild West dirt sheet, which has the same tile layout, so those patches keep the look they had.
SAND_PACK = os.path.join("4_68_SummerOfOurDiscontent_MNZPPEXMCV6O",
                         "SummerOfOurDiscontent_RiverRoadTiles-100-r496099-RUD2EF3O")
DIRT_PACK = os.path.join("4_20_WildWest_NI8B909RFITH", "WildWest_RiverRoadTiles-100-r308122-EY0OH128")


def sand_as_dirt(out_root):
    dlc = os.path.join(ASSETS, "dlc")
    sand = zipfile.ZipFile(os.path.join(dlc, SAND_PACK, "1"))
    dirt = zipfile.ZipFile(os.path.join(dlc, DIRT_PACK, "1"))
    sname = [n for n in sand.namelist() if n.lower() == "sandroadtilesheet.rgb"]
    dname = [n for n in dirt.namelist() if n.lower() == "dirtroadtilesheet.rgb"]
    assert len(sname) == 1 and len(dname) == 1, (sname, dname)
    data = dirt.read(dname[0])
    assert len(data) == sand.getinfo(sname[0]).file_size, "dirt and sand sheets differ in size"
    write_package(os.path.join(dlc, SAND_PACK), out_root, {sname[0]: data}, {})


def winter_packs():
    out = []
    for root, _, files in os.walk(os.path.join(ASSETS, "dlc")):
        if "0" in files and "1" in files and is_winter_pack(os.path.relpath(root, os.path.join(ASSETS, "dlc"))):
            out.append(root)
    return sorted(out)


def all_pack_files():
    """Lower-case file name -> whether some non-winter pack has it."""
    normal = set()
    for root, _, files in os.walk(os.path.join(ASSETS, "dlc")):
        if "0" in files and "1" in files and not is_winter_pack(os.path.relpath(root, os.path.join(ASSETS, "dlc"))):
            try:
                normal.update(n.lower() for n in zipfile.ZipFile(os.path.join(root, "1")).namelist())
            except zipfile.BadZipFile:
                continue
    return normal


def filter_package(src, out_root, keep):
    """Copy package src to the overlay with only the files named in keep (index entries and zip)."""
    out = os.path.join(out_root, os.path.relpath(src, ASSETS))
    idx = bytes(open(os.path.join(src, "0"), "rb").read())
    zpath = os.path.join(src, "1")
    old_crc = zlib.crc32(open(zpath, "rb").read()) & 0xFFFFFFFF
    at = idx.find(struct.pack(">I", old_crc))
    assert at == 0xE + idx[0xD] + 8, f"unexpected header layout in {src}"
    count_at = at + 4
    q, entries = count_at + 2, []
    while q < len(idx) - 4:
        ln = struct.unpack_from(">H", idx, q)[0]
        nl = idx[q + 2]
        entries.append((idx[q + 3:q + 3 + nl - 1].decode(), idx[q:q + 2 + ln]))
        q += 2 + ln
    assert q == len(idx) - 4 and len(entries) == struct.unpack_from(">H", idx, count_at)[0], f"{src}: entries"
    zin = zipfile.ZipFile(zpath)
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zout:
        for info in zin.infolist():
            if info.filename in keep:
                zi = zipfile.ZipInfo(info.filename, date_time=info.date_time)
                zi.compress_type = zipfile.ZIP_DEFLATED
                zi.external_attr = info.external_attr
                zout.writestr(zi, zin.read(info.filename))
    zbytes = buf.getvalue()
    kept = [e for n, e in entries if n in keep]
    new = bytearray(idx[:count_at]) + struct.pack(">H", len(kept)) + b"".join(kept) + b"\0\0\0\0"
    struct.pack_into(">I", new, at, zlib.crc32(zbytes) & 0xFFFFFFFF)
    struct.pack_into(">I", new, 6, len(new))
    struct.pack_into(">I", new, len(new) - 4, zlib.crc32(bytes(new[:-4])) & 0xFFFFFFFF)
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, "1"), "wb").write(zbytes)
    open(os.path.join(out, "0"), "wb").write(new)
    return len(entries), len(kept)


def no_winter_packs(out_root):
    normal = all_pack_files()
    total = kept_total = 0
    packs = winter_packs()
    for pack in packs:
        names = zipfile.ZipFile(os.path.join(pack, "1")).namelist()
        keep = {n for n in names if n.lower() not in normal}
        n, k = filter_package(pack, out_root, keep)
        total += n
        kept_total += k
    print(f"winter packs: {len(packs)}, kept {kept_total} of {total} files (the rest use the normal art)")


def zoom_bar_block():
    x0, y0, x1, y1 = BAR
    third = (x1 - x0) // 3
    vals = {"X0": x0, "Y0": y0, "X1": x1, "Y1": y1, "XA": x0 + third, "XB": x0 + 2 * third,
            "AX0": BAR_ANCHOR[0], "AY0": BAR_ANCHOR[1], "AX1": BAR_ANCHOR[2], "AY1": BAR_ANCHOR[3]}
    text = ZOOM_BAR
    for k in sorted(vals, key=len, reverse=True):
        text = text.replace(k, str(vals[k]))
    return text


def mod_mainhud(text):
    """Insert the zoom bar before the file's last EndGroup (the root group's end)."""
    nl = "\r\n" if "\r\n" in text else "\n"
    block = zoom_bar_block().replace("\n", nl)
    end = text.rstrip().rfind("EndGroup")
    assert end > 0, "mainhud.mnt: root EndGroup not found"
    assert "ZoomMinButton" not in text, "mainhud.mnt already has the zoom bar"
    return text[:end] + block + text[end:]


CENSUS_STEP = 100  # how far the idle button moves down (mods\hud.cpp kCensusStep)


def mod_census_button(text):
    """A census button where the idle citizens button was, and that button one step lower (Nick, 2026-12-21: "it
    should appear in the top left corner ABOVE the idle citizen button. census is always available"). It wears the
    idle button's own base; its picture comes from the HUD's resource provider, which the port answers (camera.cpp
    HudImageHook), and the port handles the press (HudPressHook). Only with --census-button: a build without the
    press handler would show a button that does nothing.
    --census-hall (2026-12-21, Nick: "confirm it only appears if city hall is built"; it did not): the idle button
    keeps its own place, in a group of its own (IdleButtonMove) that the port moves one step down while the census
    button shows, and the port shows the census button only while the Town Hall stands (mods\\hud.cpp). A build from
    before that needs the first layout, where the scripts themselves put the idle button lower."""
    nl = "\r\n" if "\r\n" in text else "\n"
    assert "CensusButton" not in text, "mainhud.mnt already has the census button"
    start = text.index('\tStartGroup "IdleCharacterButton b"')
    last = text.index('"ICO_NIC_Idle_WOquest g ', start)
    end = text.index(nl, last) + len(nl)
    part = text[start:end]
    m = re.search(r'"set area", \{(\d+),(\d+),(\d+),(\d+)\}', part)
    assert m, "mainhud.mnt: the idle button has no area"
    rect = "{%s,%s,%s,%s}" % m.groups()

    def lower(mm):
        x0, y0, x1, y1 = (int(v) for v in mm.groups())
        return "{%d,%d,%d,%d}" % (x0, y0 + CENSUS_STEP, x1, y1 + CENSUS_STEP)

    moved, n = re.subn(r"\{(\d+),(\d+),(\d+),(\d+)\}", lower, part)
    assert n >= 6, "mainhud.mnt: the idle button is laid out differently"
    if CENSUS_BUTTON == 2:
        moved = '\tStartGroup "IdleButtonMove c"' + nl + part + "\tEndGroup" + nl
    button = nl.join([
        '\tStartGroup "CensusButton b"',
        '\t\tStdLayer "set area", ' + rect,
        '\t\tStdLayer "CensusButtonBase g BSE_GENR_IdleCharacter", ' + rect,
        "\tEndGroup",
        '\tStartGroup "CensusIconGroup c"',  # a group of its own: the port makes the picture fit the disc (hud.cpp)
        '\tStdLayer "CensusButtonIcon g align c c", ' + rect,
        "\tEndGroup", ""])
    return text[:start] + button + moved + text[end:]


def mod_idle_group(text):
    """The idle citizens button and its small pictures in a group of their own (IdleCharacterGroup), so the port can
    size them apart from the level bar (mods\\hud.cpp). Nothing looks different at full size."""
    nl = "\r\n" if "\r\n" in text else "\n"
    anchor = text.index('"IdleCharacterAnchor g ')
    start = text.rindex('\tStdLayer "set canvas screen"', 0, anchor)
    last = text.index('"ICO_NIC_Idle_WOquest g ', anchor)
    end = text.index(nl, last) + len(nl)
    part = text[start:end]
    assert part.count("StartGroup") == part.count("EndGroup") == 1, "mainhud.mnt: the idle button is laid out differently"
    return text[:start] + '\tStartGroup "IdleCharacterGroup c"' + nl + part + "\tEndGroup" + nl + text[end:]


def bar_piece_files():
    """The store sort and filter bar's round parts (tools\\make_mod_art.py bar_pieces: white, coloured by the port),
    as mod_bar_*.rgb. The port loads them by name (mods\\store_src.cpp GridBar)."""
    names = [f"bar_cap_{k}_{s}" for k in ("fill", "ring") for s in ("l", "r")] + \
        [f"bar_corner_{k}_{w}" for k in ("fill", "ring") for w in ("tl", "tr", "bl", "br")] + \
        ["bar_arrow_down", "bar_arrow_up"]
    out = {}
    for n in names:
        p = os.path.join(ART, n + ".png")
        assert os.path.exists(p), "run tools\\make_mod_art.py first"
        out["mod_" + n + ".rgb"] = png_to_rgb(p, premultiply=True)
    return out


def write_pictures():
    """mods\\art\\pictures: the port's own pictures as a package of their own (0 the index, 1 the archive), which the
    port opens beside the game's packages (androidrecomp\\mods\\pictures.cpp). Made only from mods\\art, so it is
    committed. The dates are fixed: the same art gives the same bytes."""
    files = {"mod_zoombar.rgb": png_to_rgb(os.path.join(ART, "zoombar.png"))}
    files.update(store_icon_files())
    files["mod_ico_sortfilter.rgb"] = png_to_rgb(os.path.join(ART, "store_button_sortfilter.png"), premultiply=True)
    files.update(bar_piece_files())
    for n in ("job_ring", "job_disc", "job_close", "job_close_on", "job_sort", "job_arrow", "job_eye", "job_eye_off"):  # the new job list (mods\\joblist.cpp)
        files[f"mod_{n}.rgb"] = png_to_rgb(os.path.join(ART, n + ".png"), premultiply=True)
    buf = io.BytesIO()
    entries = []
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as z:
        for name in sorted(files, key=lambda s: s.encode()):
            zi = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            zi.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(zi, files[name])
            nb = name.encode() + b"\0"
            entries.append(bytes([len(nb)]) + nb + b"\x04rgb\0" + bytes([len(nb)]) + nb +
                           struct.pack(">I", len(files[name])) + b"\x00\x01\x00\x00")
    archive = buf.getvalue()
    path = b"portpictures/1\0"
    body = b"\x021\0\x01" + struct.pack(">I", zlib.crc32(archive) & 0xFFFFFFFF)  # the archive's file name and CRC32
    rest = struct.pack(">H", max(len(e) for e in entries)) + struct.pack(">H", len(path)) + path + \
        struct.pack(">HH", 1, len(body)) + body + struct.pack(">H", len(entries)) + \
        b"".join(struct.pack(">H", len(e)) + e for e in entries)
    index = b"BGrm\x03\x02" + struct.pack(">I", 10 + len(rest) + 4) + rest
    index += struct.pack(">I", zlib.crc32(index) & 0xFFFFFFFF)
    out = os.path.join(ART, "pictures")
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, "1"), "wb").write(archive)
    open(os.path.join(out, "0"), "wb").write(index)
    print(f"wrote {out}: {len(files)} pictures, index {len(index)} bytes, archive {len(archive)} bytes")
    return 0


def png_to_rgb(path, premultiply=False):
    """The game's .rgb image: 00 00 00 20, width and height as little-endian u16, then RGBA 4444 pixels as
    little-endian u16, red in the top bits (decoded from ico_mhud_irshand.rgb, 2026-12-01). The game's icons are
    premultiplied (ico_az_sort.rgb: an edge pixel of alpha 6/15 holds the blue scaled by 6/15, fully clear pixels
    are 0); premultiply=True writes them that way."""
    im = Image.open(path).convert("RGBA")
    w, h = im.size
    out = bytearray(b"\x00\x00\x00\x20" + struct.pack("<HH", w, h))
    q = lambda v: (v * 15 + 127) // 255
    for r, g, b, a in im.getdata():
        if premultiply:
            r, g, b = (r * a + 127) // 255, (g * a + 127) // 255, (b * a + 127) // 255
        out += struct.pack("<H", (q(r) << 12) | (q(g) << 8) | (q(b) << 4) | q(a))
    return bytes(out)


def write_package(src, out_root, changed, added):
    """Copy package src (folder with 0 and 1) to the overlay with files changed / added."""
    out = os.path.join(out_root, os.path.relpath(src, ASSETS))
    idx = bytearray(open(os.path.join(src, "0"), "rb").read())
    assert struct.unpack_from(">I", idx, 6)[0] == len(idx) and \
        zlib.crc32(bytes(idx[:-4])) & 0xFFFFFFFF == struct.unpack_from(">I", idx, len(idx) - 4)[0], \
        f"{src}: index header length or trailing CRC32 not as expected"
    zpath = os.path.join(src, "1")
    zin = zipfile.ZipFile(zpath)
    old_crc = zlib.crc32(open(zpath, "rb").read()) & 0xFFFFFFFF
    buf = io.BytesIO()
    # Both the index and the zip list files in byte order of their names (checked on both packages); an added file
    # goes in its sorted place in both (run zb5: appended at the end, the game read the index and never opened the
    # zip).
    infos = zin.infolist()
    for name in added:
        assert name not in zin.namelist(), f"{name} already in {src}"
    order = sorted([i.filename for i in infos] + list(added), key=lambda s: s.encode())
    assert [i.filename for i in infos] == [n for n in order if n not in added], f"{src}: zip not in name order"
    template = infos[-1]
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zout:
        for name in order:
            info = zin.getinfo(name) if name not in added else template
            data = added[name] if name in added else changed.get(name, zin.read(name))
            zi = zipfile.ZipInfo(name, date_time=info.date_time)
            zi.compress_type = zipfile.ZIP_DEFLATED
            zi.external_attr = info.external_attr
            zout.writestr(zi, data)
    zbytes = buf.getvalue()
    for n, data in changed.items():
        nb = bytes([len(n) + 1]) + n.encode() + b"\0"
        p = idx.find(nb)
        assert p >= 0, n
        q = idx.find(nb, p + len(nb))
        assert q >= 0 and q - p < 2 * len(nb) + 16, n
        s = q + len(nb)
        old = struct.unpack_from(">I", idx, s)[0]
        assert old == zin.getinfo(n).file_size, (n, old)
        struct.pack_into(">I", idx, s, len(data))
    # Header (decoded 2026-12-01): "BGrm" 03 02, u32 BE total index length at 6, u8 path length at 0xd and the
    # package path, 8 bytes, u32 BE zip CRC32, u16 BE entry count, then the entries; u32 BE CRC32 of everything
    # before it at the very end.
    at = idx.find(struct.pack(">I", old_crc))
    assert at >= 0 and at < 0x100, f"zip CRC not in the index header of {src}"
    path_end = 0xE + idx[0xD]
    assert at == path_end + 8, f"unexpected header layout in {src}"
    count_at = at + 4
    struct.pack_into(">I", idx, at, zlib.crc32(zbytes) & 0xFFFFFFFF)
    # An entry: u16 BE length of the rest, then u8 n + name\0, u8 e + ext\0, u8 n + name\0, u32 BE size, 00 01 00 00.
    for name, data in added.items():
        nb = name.encode() + b"\0"
        ext = name.rsplit(".", 1)[-1].encode() + b"\0"
        body = bytes([len(nb)]) + nb + bytes([len(ext)]) + ext + bytes([len(nb)]) + nb + struct.pack(">I", len(data)) \
            + b"\x00\x01\x00\x00"
        # find the sorted place: walk the entries (u16 length, then u8 n + name)
        q = count_at + 2
        while q < len(idx) - 4:
            ln = struct.unpack_from(">H", idx, q)[0]
            nl = idx[q + 2]
            if bytes(idx[q + 3:q + 3 + nl - 1]) > name.encode():
                break
            q += 2 + ln
        idx[q:q] = struct.pack(">H", len(body)) + body
        struct.pack_into(">H", idx, count_at, struct.unpack_from(">H", idx, count_at)[0] + 1)
    struct.pack_into(">I", idx, 6, len(idx))
    struct.pack_into(">I", idx, len(idx) - 4, zlib.crc32(bytes(idx[:-4])) & 0xFFFFFFFF)
    os.makedirs(out, exist_ok=True)
    open(os.path.join(out, "1"), "wb").write(zbytes)
    open(os.path.join(out, "0"), "wb").write(idx)
    print(f"wrote {out}: zip {len(zbytes)} bytes (CRC at index {at:#x}); changed {list(changed)}, added {list(added)}")


STORE_TEST = False
STORE_TEST_SET = """
		<ObjectSet name="ArcTest_StoreItems">
			<Object type="mtxitem" id="126" name="DonutDayDozen" />
			<Object type="gameObjectBundle" id="283500" name="MemorialChurchBundle" />
			<Object type="building" id="183900" name="StuntCannon">
				<VisibilityRequirements>
					<Requirement type="level" level="1" />
				</VisibilityRequirements>
			</Object>
			<Object type="building" id="34001" name="TheHungryHun" earlyAccessEndDate="SeasonWinter_End" limitedTime="false" />
		</ObjectSet>"""


def store_test(zin):
    """The test object set (see the module text): defined in storemenu_perm_misc.xml, listed in every copy of the
    Currency category."""
    changed = {}
    rd = lambda n: zin.read(n).decode("utf-8")
    misc = rd("storemenu_perm_misc.xml")
    assert "<Objects>" in misc
    changed["storemenu_perm_misc.xml"] = misc.replace("<Objects>", "<Objects>" + STORE_TEST_SET, 1).encode("utf-8")
    for n in zin.namelist():
        if n == "storemenu_currency.xml" or (n.startswith("autogenerated_store_") and n.endswith("_storemenu_currency.xml")):
            text = rd(n)
            tag = '<Category name="Currency">'
            assert tag in text, n
            changed[n] = text.replace(tag, tag + '\n  <ObjectSet name="ArcTest_StoreItems" />', 1).encode("utf-8")
    # Category attributes no category of the live store uses (the reader is 0x979ba4): an order text on Walls,
    # recommended first on TheVault, newest first with an exempt list on Premium.
    extra = {"Walls": ' subCategoryOrder="locked|unlocked|newItems"',
             "TheVault": ' recommendAtStart="true"',
             "Premium": ' newestFirst="true" newestFirstExemptions="unlocked"'}
    tagged = 0
    for n in zin.namelist():
        if not n.lower().endswith(".xml"):
            continue
        text = changed[n].decode("utf-8") if n in changed else rd(n)
        new = text
        for name, attrs in extra.items():
            start = '<Category name="%s" ' % name
            at = new.find(start)
            while at >= 0:
                end = new.index(">", at)
                tag = new[at:end]
                if name == "Premium":
                    tag = tag.replace(' newestFirst="false"', "")
                slash = tag.endswith("/")
                tag = (tag[:-1].rstrip() if slash else tag) + attrs + (" /" if slash else "")
                new = new[:at] + tag + new[end:]
                tagged += 1
                at = new.find(start, at + len(tag))
        if new != text:
            changed[n] = new.encode("utf-8")
    assert tagged, "no Category tags found for the test attributes"
    return changed


def main():
    # mod_scripts.py OVERLAY [--store-settings]: the store sort / filter cards only with --store-settings, so the
    # overlay that play-native.cmd uses (mods\overlay) stays matched to the stable build until a build that reads
    # the variables is promoted; tests use mods\overlay-test with the flag.
    if "--pictures" in sys.argv:
        return write_pictures()
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    store_settings = "--store-settings" in sys.argv
    global NO_WINTER, ASSETS, STORE_TEST, CENSUS_BUTTON
    NO_WINTER = "--no-winter" in sys.argv
    # --census-button (2026-12-21): play.ps1 passes it when the build it starts has the button's press handler.
    CENSUS_BUTTON = 2 if "--census-hall" in sys.argv else 1 if "--census-button" in sys.argv else False
    STORE_TEST = "--store-test" in sys.argv
    if STORE_TEST and "testruns" not in os.path.abspath(args[0] if args else "").split(os.sep):
        print("--store-test only builds into a folder under testruns")
        return 2
    # --assets=PATH: the profile's own assets folder (play.ps1 passes it). --new-scripts-only (2026-12-04, Nick:
    # "can we accomodate that automatically going forward"): only gamescripts revisions the overlay does not have
    # yet are modded and added; nothing already in the overlay is touched or removed, and the winter packs are left
    # as they are (they do not change with the scripts). play.ps1 runs this before each launch.
    for a in sys.argv[1:]:
        if a.startswith("--assets="):
            ASSETS = os.path.abspath(a.split("=", 1)[1])
    new_only = "--new-scripts-only" in sys.argv
    # --current-only (2026-12-21, Nick's first start after the census button: 17 kept revisions were made again for
    # each overlay, a minute and a half with nothing on screen): only the revision the game uses is done, the one
    # downloaded last. Copies of the others made by an older version are taken out of the overlay, so the game finds
    # them lacking and asks for them through its own refresh if it ever opens one (runtime\shim_file.cpp
    # AddScriptsToOverlay). Asked again while the newest is in place, every lacking revision is done: that call can
    # only come from the game wanting another one.
    current_only = "--current-only" in sys.argv
    if len(args) != 1:
        print(__doc__)
        return 2
    out_root = args[0]
    if new_only:
        scripts = sorted(glob.glob(os.path.join(ASSETS, "dlc", "Main", "gamescripts-r*")))
        menu = glob.glob(os.path.join(ASSETS, "dlc", "3_0_30", "menu-ipad3-*"))
        older = read_version(out_root) != version_now()

        def in_overlay(s):
            return os.path.isdir(os.path.join(out_root, os.path.relpath(s, ASSETS)))

        missing = [s for s in scripts if older or not in_overlay(s)]
        if current_only and scripts:
            # The one downloaded last, and those the game has read (the port adds each name to the overlay's
            # scripts_used.txt): the local server lists an older package than the newest one on disk.
            current = [newest_revision(scripts)]
            try:
                used = open(os.path.join(out_root, "scripts_used.txt"), encoding="utf-8").read().lower().split()
            except OSError:
                used = []
            current += [s for s in scripts if os.path.basename(s).lower() in used and s not in current]
            if older:
                for s in scripts:
                    if s not in current and in_overlay(s):
                        print(f"taking out the older version's copy of {os.path.basename(s)}")
                        shutil.rmtree(os.path.join(out_root, os.path.relpath(s, ASSETS)))
                missing = current
            elif [s for s in current if not in_overlay(s)]:
                missing = [s for s in current if not in_overlay(s)]
        for s in missing:
            print(f"modding {'' if older else 'new '}revision {os.path.basename(s)}")
            # Built in a temporary folder and moved in whole, so a failure never leaves half a package behind.
            tmp = out_root.rstrip("\\/") + "-new"
            if os.path.isdir(tmp):
                shutil.rmtree(tmp)
            r = mod_one(s, menu, tmp, store_settings)
            if r:
                return r
            dst = os.path.join(out_root, os.path.relpath(s, ASSETS))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            old = out_root.rstrip("\\/") + "-old"
            if os.path.isdir(dst):  # an older version's copy: out of the way first, deleted once the new one is in place
                if os.path.isdir(old):
                    shutil.rmtree(old)
                os.rename(dst, old)
            shutil.move(os.path.join(tmp, os.path.relpath(s, ASSETS)), dst)
            shutil.rmtree(tmp)
            if os.path.isdir(old):
                shutil.rmtree(old)
        write_version(out_root)
        print(f"new revisions added: {len(missing)}")
        return 0
    # The server delivers new gamescripts revisions (r3695899304 arrived 2026-12-02 and the game loaded it, so the
    # overlay of the old one was ignored: no zoom bar art, no sort button). Every revision present gets a modded copy,
    # so whichever one the game picks is covered.
    scripts = sorted(glob.glob(os.path.join(ASSETS, "dlc", "Main", "gamescripts-r*")))
    menu = glob.glob(os.path.join(ASSETS, "dlc", "3_0_30", "menu-ipad3-*"))
    assert scripts and len(menu) == 1, (scripts, menu)
    if current_only:
        scripts = [newest_revision(scripts)]
    for s in scripts:
        print(f"modding {os.path.basename(s)}")
        r = mod_one(s, menu, out_root, store_settings)
        if r:
            return r
    if NO_WINTER:
        no_winter_packs(out_root)
        sand_as_dirt(out_root)
    write_version(out_root)
    return 0


def newest_revision(scripts):
    """The revision downloaded last, by its archive's time (the folder's own time also changes when it is listed
    into); play.ps1 picks the same one."""
    def when(s):
        f = os.path.join(s, "1")
        return os.path.getmtime(f if os.path.isfile(f) else s)
    return max(scripts, key=when)


def version_now():
    # The number, and what was asked for on top of it (play.ps1 builds the same text): an overlay made without the
    # census button is made again once a build that has it is started, and the other way round.
    return str(MODS_VERSION) + {False: "", 1: "+census", 2: "+census2"}[CENSUS_BUTTON]


def read_version(out_root):
    try:
        with open(os.path.join(out_root, "mods_version.txt"), encoding="ascii") as f:
            return f.read().strip() or "1"
    except OSError:
        return "1"  # built before there was a number


def write_version(out_root):
    with open(os.path.join(out_root, "mods_version.txt"), "w", encoding="ascii") as f:
        f.write(f"{version_now()}\n")


def mod_one(script_dir, menu, out_root, store_settings):
    """One scripts revision. Each mod stands alone (2026-12-10, Nick: the port must not need a patch for every event):
    one that does not fit this revision is left out with a line "MOD SKIPPED" and the others still go in. (Before, the
    first that failed left the revision without any.) A mod that changes several files goes in whole or not at all."""
    zin = zipfile.ZipFile(os.path.join(script_dir, "1"))
    changed, added = {}, {}

    def step(name, *edits):  # edits: (file, function from its text to the new text, encoding)
        new = {}
        try:
            for file, fn, enc in edits:
                before = (new[file] if file in new else changed[file] if file in changed else zin.read(file)).decode(enc)
                after = fn(before)
                if after != before:
                    new[file] = after.encode(enc)
        except Exception as e:  # noqa: BLE001 (whatever is different about the new revision)
            print(f"MOD SKIPPED: {name} ({type(e).__name__}: {e})")
            return
        changed.update(new)

    def files(name, fn):  # the mod's own pictures
        try:
            added.update(fn())
        except Exception as e:  # noqa: BLE001
            print(f"MOD SKIPPED: {name} ({type(e).__name__}: {e})")

    step("zoom bar", ("mainhud.mnt", mod_mainhud, "latin-1"))
    step("idle button group", ("mainhud.mnt", mod_idle_group, "latin-1"))
    if CENSUS_BUTTON:
        step("census button", ("mainhud.mnt", mod_census_button, "latin-1"))
    if NO_WINTER:
        step("no winter: the ground", ("settings_config.xml", no_winter_look, "utf-8"))
        step("no winter: the snow flag", ("dates.xml", no_winter_flag, "utf-8"))
        step("no winter: the snow fly-bys", ("specialevents.xml", no_snow_flyby, "utf-8"))
    # The art goes into the scripts package (whose index the game has accepted edited in every run); the base menu
    # package refused a longer index (runs zb5, zb7: index read, zip never opened). A stale copy of that package in
    # the overlay is removed so the game's own one is used again.
    files("zoom bar picture", lambda: {"mod_zoombar.rgb": png_to_rgb(os.path.join(ART, "zoombar.png"))})
    files("store bar pictures", bar_piece_files)
    if not store_settings:
        write_package(script_dir, out_root, changed, added)
        return 0
    # Store sort / filter cards in the store's Settings category (see STORE_SETTINGS).
    base = "storemenu_perm_settings.xml"
    lists = [n for n in zin.namelist() if n.startswith("autogenerated_store_") and n.endswith("_" + base)]
    step("store settings cards", ("specialevents.xml", mod_specialevents, "utf-8"),
         ("miscscripts.xml", mod_miscscripts, "utf-8"),
         (base, lambda t: mod_settings_objects(mod_settings_category(t)), "utf-8"),
         *[(n, mod_settings_category, "utf-8") for n in lists])
    if STORE_TEST:
        changed.update(store_test(zin))
    files("store settings pictures", store_icon_files)
    # The store title bar's sort-and-filter button picture (Nick picked option C, 2026-12-02;
    # tools\mock_sort_filter_icons.py). The port loads it by name onto the store's help button (arc_boot).
    files("store button picture", lambda: {
        "mod_ico_sortfilter.rgb": png_to_rgb(os.path.join(ART, "store_button_sortfilter.png"), premultiply=True)})
    write_package(script_dir, out_root, changed, added)
    for m in menu:  # none yet while a new player's content is still downloading
        stale = os.path.join(out_root, os.path.relpath(m, ASSETS))
        for f in ("0", "1"):
            p = os.path.join(stale, f)
            if os.path.exists(p):
                os.remove(p)
                print(f"removed stale overlay copy {p}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
