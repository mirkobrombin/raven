#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Generates the Steam client bridge tables from Proton's lsteamclient.

Reads only Proton's BSD-3-Clause generated files (Valve): the Windows vtable order from win<Interface>.c, the Linux declaration order
from unix_private_generated.h, parameter names and types from unixlib_generated.h, and the 64-bit callback layouts from
steamclient_structs_generated.h and unixlib_generated.cpp. Writes:

  native/guest/raven-steamclient/interfaces.inc  the MSVC-ABI vtables of steamclient64.dll, one function per method
  native/nt/steam_methods.inc                    the host side: how each method's words and guest buffers reach steamclient.so

Usage: generate-steam-bridge.py PROTON/lsteamclient   (run from the repository root)
"""
import re
import sys
from pathlib import Path

INTERFACES = [
    ('ISteamClient', 'SteamClient020'), ('ISteamClient', 'SteamClient017'), ('ISteamClient', 'SteamClient014'), ('ISteamUser', 'SteamUser021'), ('ISteamUser', 'SteamUser017'), ('ISteamAppTicket', 'STEAMAPPTICKET_INTERFACE_VERSION001'), ('ISteamFriends', 'SteamFriends017'),
    ('ISteamUtils', 'SteamUtils010'), ('ISteamUtils', 'SteamUtils007'), ('ISteamApps', 'STEAMAPPS_INTERFACE_VERSION008'),
    ('ISteamUserStats', 'STEAMUSERSTATS_INTERFACE_VERSION012'), ('ISteamInput', 'SteamInput006'),
    ('ISteamController', 'SteamController008'), ('ISteamScreenshots', 'STEAMSCREENSHOTS_INTERFACE_VERSION003'),
]
# Callback id ranges of those interfaces, whose 64-bit layouts are converted (k_iSteamUserCallbacks and the others).
CALLBACK_RANGES = [(100, 200), (300, 400), (700, 800), (1000, 1100), (1100, 1200), (2800, 2900)]

SCALARS = {'int8_t': 'signed char', 'uint8_t': 'unsigned char', 'char': 'char', 'int16_t': 'short', 'uint16_t': 'unsigned short',
           'int32_t': 'int', 'uint32_t': 'unsigned int', 'int64_t': 'long long', 'uint64_t': 'unsigned long long',
           'CSteamID': 'unsigned long long', 'CGameID': 'unsigned long long'}
HOST_SCALARS = {'CSteamID': 'uint64_t', 'CGameID': 'uint64_t'}
ELEMENT = {'int8_t': 1, 'uint8_t': 1, 'char': 1, 'int16_t': 2, 'uint16_t': 2, 'int32_t': 4, 'uint32_t': 4, 'int64_t': 8,
           'uint64_t': 8, 'float': 4, 'double': 8, 'CSteamID': 8}
# Pointers that are arrays: (method, parameter) -> (count parameter or fixed count, bytes per element). The rest point at one value.
ARRAYS = {
    ('GetInstalledDepots', 'pvecDepots'): ('cMaxDepots', 4),
    ('DownloadLeaderboardEntriesForUsers', 'prgUsers'): ('cUsers', 8),
    ('GetDownloadedLeaderboardEntry', 'pDetails'): ('cDetailsMax', 4),
    ('UploadLeaderboardScore', 'pScoreDetails'): ('cScoreDetailsCount', 4),
    ('DownloadClanActivityCounts', 'psteamIDClans'): ('cClansToRequest', 8),
    ('GetFriendsGroupMembersList', 'pOutSteamIDMembers'): ('nMembersCount', 8),
    ('GetConnectedControllers', 'handlesOut'): (16, 8),          # STEAM_INPUT_MAX_COUNT
    ('GetActiveActionSetLayers', 'handlesOut'): (16, 8),         # STEAM_INPUT_MAX_ACTIVE_LAYERS
    ('GetDigitalActionOrigins', 'originsOut'): (8, 4),           # STEAM_INPUT_MAX_ORIGINS
    ('GetAnalogActionOrigins', 'originsOut'): (8, 4),
    # cubData counts bytes (Steam's documentation); the host buffer also holds that many elements, should a caller count them.
    ('GetGlobalStatHistory', 'pData'): ('cubData', 1),
}
# Byte buffers that Steam reads but the header does not mark const.
INPUT_BUFFERS = {('RequestEncryptedAppTicket', 'pDataToInclude')}
# Paths: Steam's are Linux paths, the program's are DOS paths (Proton's PATH_CONV_METHODS for these interfaces, and its glyph methods).
PATH_OUT = {('GetUserDataFolder', 'pchBuffer'): False, ('GetAppInstallDir', 'pchFolder'): True}  # True: the result is the bytes copied
PATH_IN = {('GetFileDetails', 'pszFileName'), ('CheckFileSignature', 'szFileName'),
           ('SetInputActionManifestFilePath', 'pchInputActionManifestAbsolutePath'),
           ('AddScreenshotToLibrary', 'pchFilename'), ('AddScreenshotToLibrary', 'pchThumbnailFilename'),
           ('AddVRScreenshotToLibrary', 'pchFilename'), ('AddVRScreenshotToLibrary', 'pchVRFilename')}
PATH_RESULTS = {'GetGlyphPNGForActionOrigin', 'GetGlyphSVGForActionOrigin', 'GetGlyphForActionOrigin_Legacy', 'GetGlyphForXboxOrigin'}
# A size passed right after a byte buffer is named so.
SIZE_NAME = re.compile(r'(c|cb|cch|cub|n|un)[A-Z]')
# Function pointers given to Steam: the host passes its own stand-in.
# shortcut: Steam Input action events are not bridged (the program is told on stderr); bridge them when a game needs them.
CALLBACK_POINTERS = {'SetWarningMessageHook': 'nullptr', 'EnableActionEventCallbacks': 'c.unbridged(c.word(0), "Steam Input action events")',
                     'Set_SteamAPI_CCheckCallbackRegisteredInProcess': 'reinterpret_cast<void *>(&steam_callback_registered)',
                     'DEPRECATED_Set_SteamAPI_CPostAPIResultInProcess': 'reinterpret_cast<void *>(&steam_post_result)',
                     'DEPRECATED_Remove_SteamAPI_CPostAPIResultInProcess': 'reinterpret_cast<void *>(&steam_post_result)'}
STRUCT_RETURNS = {'CSteamID': 'uint64_t', 'InputAnalogActionData_t': 'InputAnalogActionData_t',
                  'InputDigitalActionData_t': 'InputDigitalActionData_t', 'InputMotionData_t': 'InputMotionData_t'}
# Structures copied whole through a pointer (the same layout on both sides) and those converted between the 64-bit layouts.
PLAIN_STRUCTS = {'FriendGameInfo_t', 'SteamIPAddress_t', 'ScePadTriggerEffectParam', 'InputAnalogActionData_t',
                 'InputDigitalActionData_t', 'InputMotionData_t'}


def fail(message):
    sys.exit('generate-steam-bridge: ' + message)


def split_member(line):
    line = line.strip().rstrip(';').strip()
    kind, name = line.rsplit(' ', 1)
    while name.startswith('*'):
        kind, name = kind + ' *', name[1:]
    return kind.strip(), name


def normalize(kind):
    kind = re.sub(r'\b[wu](64)?_', '', kind)
    kind = re.sub(r'\s*\*\s*', ' *', kind.replace('W_CDECL', '').replace('U_CDECL', ''))
    return re.sub(r'\s+', ' ', kind).replace('( ', '(').replace(' )', ')').strip()


def struct_text(structs, name):
    found = re.search(r'#pragma pack\( push, (\d+) \)\nstruct %s\n\{\n(.*?)\n\};' % re.escape(name), structs, re.S)
    if not found:
        fail('no structure ' + name)
    body = re.sub(r'#ifdef __cplusplus.*?#endif /\* __cplusplus \*/\n?', '', found.group(2), flags=re.S)
    body = re.sub(r'[WU](?:32|64)_ARRAY\((\w+), (\d+), (\w+)\)', r'\1 \3[\2]', body)
    return int(found.group(1)), [line.strip() for line in body.split('\n') if line.strip()]


def converter(structs, plain, out):
    fields = host_struct(structs, 'w64_' + plain, out)
    host_struct(structs, 'u64_' + plain, out)
    out.append('void convert(w64_%s &to, const u64_%s &from)\n{\n%s\n}' % (plain, plain, '\n'.join(
        '\tstd::memcpy(&to.%s, &from.%s, sizeof from.%s);' % (f, f, f) for f in fields)))


def host_struct(structs, name, out):
    pack, members = struct_text(structs, name)
    out.append('#pragma pack(push, %d)\nstruct %s {\n%s\n};\n#pragma pack(pop)' % (pack, name, '\n'.join('\t' + m for m in members)))
    return [split_member(m)[1].split('[')[0] for m in members if not m.split()[-1].startswith('__pad')]


def main():
    proton = Path(sys.argv[1])
    unixlib = (proton / 'unixlib_generated.h').read_text()
    private = (proton / 'unix_private_generated.h').read_text()
    structs = (proton / 'steamclient_structs_generated.h').read_text()
    callbacks = (proton / 'unixlib_generated.cpp').read_text()

    methods = []  # (interface index, windows slot, linux slot, name, return type, [(type, name)])
    for index, (cls, version) in enumerate(INTERFACES):
        win = (proton / ('win%s.c' % cls)).read_text()
        table = re.search(r'__ASM_VTABLE\(win%s_%s,(.*?)\);' % (cls, version), win, re.S)
        names = re.findall(r'VTABLE_ADD_FUNC\(win%s_%s_(\w+)\)' % (cls, version), table.group(1))
        body = re.search(r'^struct u_%s_%s\n\{\n#ifdef __cplusplus\n(.*?)#endif' % (cls, version), private, re.S | re.M).group(1)
        linux = []
        for line in body.strip().split('\n'):
            parsed = re.match(r'\s*virtual (.*?)\b(\w+)\((.*)\) = 0;', line)
            arguments = parsed.group(3).strip()
            linux.append((parsed.group(2), [normalize(a) for a in re.split(r',\s*(?![^()]*\))', arguments)] if arguments else []))
        for slot, name in enumerate(names):
            params = re.search(r'^struct %s_%s_%s_params\n\{\n(.*?)^\};' % (cls, version, name), unixlib, re.S | re.M)
            members = [split_member(m) for m in params.group(1).strip().split('\n')[1:]]
            members = [(re.sub(r'\(\*W_CDECL \w*\)', '(*)', k), n) if '(*' in k else (k, n) for k, n in members]
            result = next((k for k, n in members if n == '_ret'), 'void')
            arguments = [(k, n) for k, n in members if n != '_ret']
            base = re.sub(r'_2$', '', name)
            candidates = [i for i, (n, _) in enumerate(linux) if n == base]
            if len(candidates) > 1:
                wanted = [normalize(k) for k, _ in arguments]
                candidates = [i for i in candidates if linux[i][1] == wanted]
            if len(candidates) != 1:
                fail('cannot place %s::%s in the Linux vtable' % (cls, name))
            methods.append((index, slot, candidates[0], base, result, arguments))

    guest, host, types = [], [], []
    for name in sorted(STRUCT_RETURNS.values()) + sorted(PLAIN_STRUCTS - set(STRUCT_RETURNS.values())):
        if name != 'uint64_t' and name not in ('SteamIPAddress_t', 'ScePadTriggerEffectParam'):
            host_struct(structs, name, types)
    types.append('struct SteamIPAddress_t { uint8_t bytes[20]; };\nstruct ScePadTriggerEffectParam { uint8_t bytes[120]; };')
    converted = set()

    for number, (index, slot, linux_slot, name, result, arguments) in enumerate(methods):
        cls, version = INTERFACES[index]
        names = [n for _, n in arguments]
        words, guest_params, host_args, before, after = [], [], [], [], []
        struct_return = result.endswith(' *') and result[:-2] in STRUCT_RETURNS
        if struct_return:
            guest_params.append('void *ret')
            words.append('(UINT64)ret')
        for position, (kind, arg) in enumerate(arguments):
            word = 'c.word(%d)' % (len(words))
            following = names[position + 1] if position + 1 < len(names) else None
            if '(*' in kind:
                guest_params.append('void *a%d' % position)
                words.append('(UINT64)a%d' % position)
                host_args.append(CALLBACK_POINTERS[name])
                continue
            if kind in ('float', 'double'):
                guest_params.append('%s a%d' % (kind, position))
                words.append('steam_%s_bits(a%d)' % (kind, position))
                host_args.append('std::bit_cast<%s>(%s(%s))' % (kind, 'uint32_t' if kind == 'float' else 'uint64_t', word))
                continue
            if kind in SCALARS:
                guest_params.append('%s a%d' % (SCALARS[kind], position))
                words.append('(UINT64)a%d' % position)
                host_args.append('%s(%s)' % (HOST_SCALARS.get(kind, kind), word))
                continue
            if not kind.endswith('*'):
                fail('%s::%s: no rule for %s %s' % (cls, name, kind, arg))
            guest_params.append('%s a%d' % ('const char *' if kind == 'const char *' else 'void *', position))
            words.append('(UINT64)a%d' % position)
            pointee = kind[:-1].strip()
            const = pointee.startswith('const ')
            pointee = pointee.replace('const ', '')
            if kind == 'const char *':
                before.append('const auto s%d = c.%s(%s);' % (position, 'host_path' if (name, arg) in PATH_IN else 'text', word))
                host_args.append('s%d.get()' % position)
                continue
            size, element = None, None
            if (name, arg) in ARRAYS:
                count, element = ARRAYS[(name, arg)]
                size = str(count) if isinstance(count, int) else 'c.count(%d)' % (len(words) + names[position + 1:].index(count))
            elif pointee in ('void', 'char', 'uint8_t') and following:
                if not SIZE_NAME.match(following):
                    fail('%s::%s: %s is not the size of %s' % (cls, name, following, arg))
                size, element = 'c.count(%d)' % len(words), 1
            elif pointee in ELEMENT:
                size, element = '1', ELEMENT[pointee]
            elif pointee in PLAIN_STRUCTS:
                size, element = '1', 'sizeof(%s)' % pointee
            elif pointee.startswith('w_'):
                plain = pointee[2:]
                if plain not in converted:
                    converted.add(plain)
                    converter(structs, plain, types)
                before.append('u64_%s u%d{};\nauto b%d = c.bytes(%s, sizeof(w64_%s));' % (plain, position, position, word, plain))
                host_args.append('b%d.data() ? &u%d : nullptr' % (position, position))
                after.append('if (b%d.data()) {\n\tconvert(*static_cast<w64_%s *>(b%d.data()), u%d);\n\tb%d.put();\n}'
                             % (position, plain, position, position, position))
                continue
            else:
                fail('%s::%s: no rule for %s %s' % (cls, name, kind, arg))
            if (name, arg) == ('GetGlobalStatHistory', 'pData'):
                before.append('auto b%d = c.bytes(%s, %s, 8);' % (position, word, size))
            else:
                before.append('auto b%d = c.bytes(%s, %s * %s);' % (position, word, size, element))
            host_args.append('b%d.data()' % position)
            if (name, arg) in PATH_OUT:
                after.append(('const auto path_size = r ? c.put_path(b%d) : 0;' if PATH_OUT[(name, arg)] else 'if (r)\n\tc.put_path(b%d);') % position)
            elif not (const or (name, arg) in INPUT_BUFFERS):
                after.append('b%d.put();' % position)

        signature = ', '.join(['void *'] + [normalize_host(k) for k, _ in arguments])
        ret_host = 'void'
        if struct_return:
            ret_host = STRUCT_RETURNS[result[:-2]]
        elif result == 'struct u_iface':
            ret_host = 'void *'
        elif result == 'struct u_buffer':
            ret_host = 'const char *'
        elif result != 'void':
            ret_host = HOST_SCALARS.get(result, result)
        call = 'c.call<%s%s>(%d%s)' % (ret_host, ''.join(', ' + normalize_host(k) for k, _ in arguments), linux_slot,
                                      ''.join(', ' + a for a in host_args))
        if name == 'ConnectToGlobalUser':
            call = 'c.connect_user(%d)' % linux_slot
        if name == 'GetAPICallResult':
            lines = ['return c.call_result(%d);' % linux_slot]
        elif struct_return:
            lines = ['const auto r = %s;' % call] + after + ['c.put(c.word(0), r);', 'return 0;']
        elif result == 'struct u_iface':
            handle = lambda *wanted: next(('int32_t(c.word(%d))' % names.index(n) for n in wanted if n in names), '-1')
            lines = ['return c.object(%s, s%d.get(), %s, %s);' % (call, names.index('pchVersion'), handle('hSteamPipe'),
                                                                 handle('hSteamUser', 'hSteamuser'))]
        elif result == 'struct u_buffer':
            lines = ['const char *r = %s;' % call] + after
            if name in PATH_RESULTS:
                lines += ['const auto path = c.dos_path(r);', 'return c.put_text(r ? path.c_str() : nullptr, %d);' % len(words)]
            else:
                lines += ['return c.put_text(r, %d);' % len(words)]
        elif result == 'void':
            # The objects of a released user, or all but the client after DestroyAllInterfaces, are Steam's no longer.
            release = {'ReleaseUser': ['c.forget(int32_t(c.word(0)), int32_t(c.word(1)));'],
                       'DestroyAllInterfaces': ['c.forget(0, 0);']}.get(name, [])
            lines = [call + ';'] + after + release + ['return 0;']
        else:
            value = 'uint64_t(std::make_unsigned_t<%s>(r))' % ret_host
            if name == 'GetAppInstallDir':
                value = 'path_size'
            # The objects of a released pipe or user are Steam's no longer.
            release = {'BReleaseSteamPipe': ['if (r)', '\tc.forget(int32_t(c.word(0)), 0);'],
                       'BShutdownIfAllPipesClosed': ['if (r)', '\tc.forget(0, 0);']}.get(name, [])
            lines = ['const auto r = %s;' % call] + after + release + ['return %s;' % value]
        if name == 'GetAPICallResult':
            before = []
        host.append('case %d: { // %s::%s\n%s\n}' % (number, version, name, indent(before + lines)))

        word_count = len(words) + (2 if result == 'struct u_buffer' else 0)
        array = 'UINT64 w[%d] = {%s};' % (max(word_count, 1), ', '.join(words) or '0')
        params = ', '.join(['struct steam_object *self'] + guest_params)
        if struct_return:
            body = '%s\n\tsteam_call(self, %d, w);\n\treturn ret;' % (array, number)
            returns = 'void *'
        elif result == 'struct u_iface':
            body = '%s\n\treturn steam_wrap(a%d, steam_call(self, %d, w));' % (array, names.index('pchVersion'), number)
            returns = 'void *'
        elif result == 'struct u_buffer':
            body = '%s\n\treturn steam_text(self, %d, w, %d);' % (array, number, len(words))
            returns = 'const char *'
        elif result in ('float', 'double'):
            fail('%s::%s: no rule for a %s result' % (cls, name, result))
        else:
            body = '%s\n\treturn steam_call(self, %d, w);' % (array, number)
            returns = 'UINT64'
        guest.append('/* %s::%s */\nstatic %s m%d(%s)\n{\n\t%s\n}' % (version, name, returns, number, params, body))

    tables = []
    for index, (cls, version) in enumerate(INTERFACES):
        entries = ['m%d' % n for n, m in enumerate(methods) if m[0] == index]
        tables.append('static const void *const vtable%d[] = {\n\t%s,\n};' % (index, ',\n\t'.join(entries)))
    guest.append('\n'.join(tables))
    guest.append('static const struct steam_interface steam_interfaces[] = {\n%s\n};' % ',\n'.join(
        '\t{"%s", vtable%d}' % (version, index) for index, (_, version) in enumerate(INTERFACES)))

    table = next(t for t in re.finditer(r'const struct callback_def callback_data\[\] =\n\{\n(.*?)\n\};', callbacks, re.S) if 'w64_' in t.group(1))
    entries = []
    for entry in re.finditer(r'\{ (\d+), (\d+), (\d+), (\d+), \[\]\( void \*d, const void \*s \)\{ \*\(w64_(\w+) \*\)d', table.group(1)):
        ident, w_len, u_len, plain = int(entry.group(1)), int(entry.group(3)), int(entry.group(4)), entry.group(5)
        # The same size on both sides means one layout (Proton declares the two names as one structure).
        if not any(low <= ident < high for low, high in CALLBACK_RANGES) or w_len == u_len:
            continue
        if plain not in converted:
            converted.add(plain)
            converter(structs, plain, types)
        entries.append('\t{%d, %d, %d, [](void *to, const void *from) { convert(*static_cast<w64_%s *>(to), *static_cast<const u64_%s *>(from)); }},'
                       % (ident, w_len, u_len, plain, plain))

    header = ('/* Generated by scripts/generate-steam-bridge.py from Proton\'s lsteamclient; do not edit.\n'
              ' * Copyright (c) 2018-2022 Valve Corporation. BSD-3-Clause: see LICENSES/Proton.txt. */\n')
    Path('native/guest/raven-steamclient/interfaces.inc').write_text(header + '\n\n'.join(guest) + '\n')
    Path('native/nt/steam_methods.inc').write_text(header + 'typedef struct { uint8_t _[8]; } CSteamID;\ntypedef struct { uint8_t _[8]; } CGameID;\n\n'
        + '\n\n'.join(types) + '\n\n// The 64-bit callbacks of these interfaces whose layout differs between Windows and Linux, by id and sizes.\n'
        + 'constexpr SteamCallbackLayout steam_callback_layouts[] = {\n' + '\n'.join(entries) + '\n};\n\n'
        + 'constexpr SteamInterface steam_interfaces[] = {\n' + '\n'.join('\t{"%s", %d, %d},' % (
            version, next(n for n, m in enumerate(methods) if m[0] == index), sum(1 for m in methods if m[0] == index))
            for index, (_, version) in enumerate(INTERFACES)) + '\n};\n\n'
        + '// Calls one method of the object by its number; the value the guest receives.\nuint64_t steam_method(SteamCall &c, uint32_t method)\n{\n\tswitch (method) {\n'
        + '\n'.join(indent([h]) for h in host) + '\n\t}\n\treturn 0;\n}\n')


def normalize_host(kind):
    if '(*' in kind:
        return 'void *'
    kind = kind.replace('struct u_iface', 'void *').replace('struct u_buffer', 'const char *')
    kind = re.sub(r'\bw_(\w+)', r'u64_\1', kind)
    return HOST_SCALARS.get(kind, kind)


def indent(lines):
    return '\n'.join('\t' + l for block in lines for l in block.split('\n') if block)


if __name__ == '__main__':
    main()
