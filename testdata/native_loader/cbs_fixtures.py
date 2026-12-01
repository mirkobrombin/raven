#!/usr/bin/env python3
"""Writes a servicing package as Windows Update ships one for dism /Add-Package: a cabinet with the update's package, two packages it
holds, one for a Windows client and one only for servers, and the manifests of their components with their payload files."""
from pathlib import Path
import struct
import sys

TOKEN = 'publicKeyToken="31bf3856ad364e35"'
NETFX = 'version="1.0.0.0" language="neutral" buildType="release" publicKeyToken="b03f5f7f11d50a3a"'
HEAD = '<?xml version="1.0" encoding="utf-8"?>\n<assembly xmlns="urn:schemas-microsoft-com:asm.v3" manifestVersion="1.0">\n'


def package(name, parent, components):
    updates = "".join(f'<update name="{name}-{index}"><component><assemblyIdentity name="{component}" {NETFX} processorArchitecture="amd64" />'
                      f'</component></update>\n' for index, component in enumerate(components))
    return (f'{HEAD}<assemblyIdentity name="{name}" version="10.0.1.0" language="neutral" processorArchitecture="amd64" {TOKEN} />\n'
            f'<package identifier="KB1234567" releaseType="Update"><parent buildCompare="GE" integrate="separate" disposition="detect">\n'
            f'<assemblyIdentity name="{parent}" version="10.0.19041.1" processorArchitecture="amd64" language="neutral" {TOKEN} /></parent>\n'
            f'{updates}</package></assembly>\n')


def component(name, arch, body):
    return f'{HEAD}<assemblyIdentity name="{name}" {NETFX} processorArchitecture="{arch}" />\n{body}</assembly>\n'


def framework(arch, folder, values):
    link = ('<link destination="$(runtime.windows)\\Microsoft.NET\\assembly\\GAC_MSIL\\Raven.Cbs\\v4.0_1.0.0.0__b03f5f7f11d50a3a\\'
            'Raven.Cbs.dll" />' if arch == "amd64" else "")
    cached = ('<file name="Raven.Cbs.Native.dll" destinationPath="$(runtime.windows)\\Microsoft.NET\\Framework64\\v4.0.30319\\" '
              'importPath="$(build.nttree)\\"><gac clrarch="amd64" clrversion="4.0" managedversion="4.0.0.0" /></file>\n' if arch == "amd64" else "")
    return component("Raven-Cbs", arch, f'<file name="Raven.Cbs.dll" destinationPath="$(runtime.windows)\\Microsoft.NET\\{folder}\\v4.0.30319\\" '
                     f'sourceName="Raven.Cbs.dll.txt" importPath="$(build.nttree)\\">{link}<gac clrarch="msil" fileCopy="false" /></file>\n{cached}'
                     f'<registryKeys><registryKey keyName="HKEY_LOCAL_MACHINE\\SOFTWARE\\Raven\\Cbs">{values}</registryKey>\n'
                     '<registryKey keyName="HKEY_CLASSES_ROOT\\Raven.Cbs"><registryValue name="" value="Raven &amp; CBS" valueType="REG_SZ" />'
                     '</registryKey></registryKeys>\n')


VALUES = ('<registryValue name="Path" value="$(runtime.windows)\\Microsoft.NET\\Framework64\\" valueType="REG_SZ" />'
          '<registryValue name="Release" value="533325" valueType="REG_DWORD" />'
          '<registryValue name="Flags" valueType="REG_DWORD" value="0x00000010" />'
          '<registryValue name="Names" valueType="REG_MULTI_SZ" value="&quot;a b&quot;,&quot;&quot;,&quot;c&quot;" />'
          '<registryValue name="Types" valueType="REG_BINARY" value="0102FF" />'
          '<registryValue name="Home" valueType="REG_EXPAND_SZ" value="%SystemRoot%\\Raven" />'
          '<registryValue name="Tools" value="$$(assembly.empty)(Registry:HKEY_LOCAL_MACHINE\\SOFTWARE\\Raven@Folder)" valueType="REG_SZ" />')
DEPLOYMENT = ('<deployment />' + "".join(
    f'<dependency discoverable="false"><dependentAssembly dependencyType="install"><assemblyIdentity name="Raven-Cbs" {NETFX} '
    f'processorArchitecture="{arch}" /></dependentAssembly></dependency>\n' for arch in ("amd64", "x86")))
SERVER = '<file name="server.txt" destinationPath="$(runtime.windows)\\Raven\\" sourceName="server.txt" importPath="$(build.nttree)\\" />\n'


def cabinet(files):
    """A cabinet of one folder whose data blocks are stored, not compressed; a zero checksum is one that was not computed."""
    names = [name.replace("/", "\\").encode() + b"\0" for name, _ in files]
    payload = b"".join(data for _, data in files)
    blocks = [payload[at:at + 32768] for at in range(0, len(payload), 32768)] or [b""]
    entries_at = 36 + 8
    data_at = entries_at + sum(16 + len(name) for name in names)
    total = data_at + sum(8 + len(block) for block in blocks)
    out = struct.pack("<4sIIIIIBBHHHHH", b"MSCF", 0, total, 0, entries_at, 0, 3, 1, 1, len(files), 0, 1, 0)
    out += struct.pack("<IHH", data_at, len(blocks), 0)
    offset = 0
    for (_, data), name in zip(files, names):
        out += struct.pack("<IIHHHH", len(data), offset, 0, 0x5b39, 0, 0x20) + name
        offset += len(data)
    return out + b"".join(struct.pack("<IHH", 0, len(block), len(block)) + block for block in blocks)


def main(output):
    stems = {"Raven-Cbs-Deployment": "amd64_raven-cbs-deployment_b03f5f7f11d50a3a_1.0.0.0_none_0001",
             ("Raven-Cbs", "amd64"): "amd64_raven-cbs_b03f5f7f11d50a3a_1.0.0.0_none_0002",
             ("Raven-Cbs", "x86"): "x86_raven-cbs_b03f5f7f11d50a3a_1.0.0.0_none_0003",
             "Raven-Cbs-Server": "amd64_raven-cbs-server_b03f5f7f11d50a3a_1.0.0.0_none_0004"}
    files = [
        ("update.mum", package("Package_for_KB1234567", "Microsoft-Windows-ProfessionalEdition", []).replace(
            "</package>", '<update name="client"><package integrate="hidden"><assemblyIdentity name="Package_1_for_KB1234567" '
            f'version="10.0.1.0" language="neutral" processorArchitecture="amd64" {TOKEN} /></package></update>'
            '<update name="server"><package integrate="hidden"><assemblyIdentity name="Package_2_for_KB1234567" '
            f'version="10.0.1.0" language="neutral" processorArchitecture="amd64" {TOKEN} /></package></update></package>')),
        ("package_1_for_kb1234567~31bf3856ad364e35~amd64~~10.0.1.0.mum",
         package("Package_1_for_KB1234567", "Microsoft-Windows-Client-Desktop-Required-Package04111", ["Raven-Cbs-Deployment"])),
        ("package_2_for_kb1234567~31bf3856ad364e35~amd64~~10.0.1.0.mum",
         package("Package_2_for_KB1234567", "Microsoft-Windows-ServerCore-SKU-Foundation-merged-Package", ["Raven-Cbs-Server"])),
        (stems["Raven-Cbs-Deployment"] + ".manifest", component("Raven-Cbs-Deployment", "amd64", DEPLOYMENT)),
        (stems["Raven-Cbs", "amd64"] + ".manifest", framework("amd64", "Framework64", VALUES)),
        (stems["Raven-Cbs", "x86"] + ".manifest", framework("x86", "Framework", '<registryValue name="Wow" value="1" valueType="REG_DWORD" />')),
        (stems["Raven-Cbs-Server"] + ".manifest", component("Raven-Cbs-Server", "amd64", SERVER)),
        (stems["Raven-Cbs", "amd64"] + "/Raven.Cbs.dll", b"raven cbs 64"),
        (stems["Raven-Cbs", "amd64"] + "/Raven.Cbs.Native.dll", b"raven cbs native"),
        (stems["Raven-Cbs", "x86"] + "/Raven.Cbs.dll", b"raven cbs 32"),
        (stems["Raven-Cbs-Server"] + "/server.txt", b"server only"),
    ]
    files = [(name, data.encode() if isinstance(data, str) else data) for name, data in files]
    Path(output).write_bytes(cabinet(files))


if __name__ == "__main__":
    main(sys.argv[1])
