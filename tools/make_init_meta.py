"""make_init_meta.py RES_DIR OUT [KEY=VALUE ...] -- build the text Android hands the game's ScorpioJNI.init.

On Android, ScorpioJNI.start() (the APK's Java) walks the application's manifest meta-data and passes init() one
"key=value" line per entry. The game's native side takes its settings from that block: server address, SellId,
ServerEnvironment, Region, TntGameId, LandDataVersion, MHClientVersion, ServerAPIVersion, DLC location and more.
The port used to pass the work folder path there and supply a few of the settings as invented preferences.

RES_DIR is a jadx resources folder of the APK (holding AndroidManifest.xml and res\\values\\strings.xml), e.g.
_deps\\jadx\\springfield-v08-res\\resources. OUT is written with LF line ends. KEY=VALUE arguments replace or add
entries (for a profile that points the same game at another server). The output is game data: never commit it.

Only meta-data directly under <application> is used, as ApplicationInfo.metaData holds. A value written
@string/NAME is replaced by that string; entries given as android:resource are skipped (their value is a resource
number the game does not read)."""
import os
import re
import sys
import xml.etree.ElementTree as ET

A = '{http://schemas.android.com/apk/res/android}'


def main():
    res_dir, out = sys.argv[1], sys.argv[2]
    overrides = dict(a.split('=', 1) for a in sys.argv[3:])
    strings = {}
    spath = os.path.join(res_dir, 'res', 'values', 'strings.xml')
    if os.path.exists(spath):
        for s in ET.parse(spath).getroot().iter('string'):
            strings[s.get('name')] = s.text or ''
    app = ET.parse(os.path.join(res_dir, 'AndroidManifest.xml')).getroot().find('application')
    entries = []
    for md in app.findall('meta-data'):
        name = md.get(A + 'name')
        value = md.get(A + 'value')
        if value is None:
            continue  # android:resource
        m = re.fullmatch(r'@string/(\w+)', value)
        if m:
            value = strings.get(m.group(1), value)
        entries.append([name, value])
    for k, v in overrides.items():
        for e in entries:
            if e[0] == k:
                e[1] = v
                break
        else:
            entries.append([k, v])
    with open(out, 'w', encoding='utf-8', newline='\n') as f:
        for k, v in entries:
            f.write('%s=%s\n' % (k, v))
    print('%d entries written to %s' % (len(entries), out))


if __name__ == '__main__':
    main()
