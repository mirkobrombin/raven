#!/usr/bin/env python3
"""Builds a signed package from the test executables, a full-trust program and an app of the Windows Runtime that runs its own view,
using a key made for this test run."""
import hashlib
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import uuid
import zlib

from appx_fixtures import Writer, block_map


PUBLISHER = "CN=Raven MSIX Test"
INDIRECT_DATA = "1.3.6.1.4.1.311.2.1.4"
MANIFEST = """<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10"
         xmlns:uap="http://schemas.microsoft.com/appx/manifest/uap/windows10"
         xmlns:rescap="http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities"
         IgnorableNamespaces="uap rescap">
  <Identity Name="Raven.MsixTest" Publisher="{publisher}" Version="1.2.3.4" ProcessorArchitecture="{arch}" />
  <Properties>
    <DisplayName>Raven MSIX test</DisplayName><PublisherDisplayName>Raven</PublisherDisplayName><Logo>Store.png</Logo>
  </Properties>
  <Dependencies><TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.19041.0" />
    <PackageDependency Name="Raven.MsixFramework" Publisher="{publisher}" MinVersion="2.0.0.0" /></Dependencies>
  <Resources><Resource Language="en-us" /></Resources>
  <Applications>
    <Application Id="Main" Executable="app.exe" EntryPoint="Windows.FullTrustApplication">
      <uap:VisualElements DisplayName="Raven MSIX test" Description="Raven MSIX test" BackgroundColor="transparent"
                          Square150x150Logo="Tile.png" Square44x44Logo="Small.png" />
    </Application>
    <Application Id="View" Executable="view.exe" EntryPoint="Raven.View.App">
      <uap:VisualElements DisplayName="Raven view test" Description="Raven view test" BackgroundColor="transparent"
                          Square150x150Logo="Tile.png" Square44x44Logo="Small.png" />
      <Extensions><uap:Extension Category="windows.protocol"><uap:Protocol Name="raven-view-test" /></uap:Extension></Extensions>
    </Application>
  </Applications>
  <Capabilities><rescap:Capability Name="runFullTrust" /></Capabilities>
</Package>
"""
FRAMEWORK = """<?xml version="1.0" encoding="utf-8"?>
<Package xmlns="http://schemas.microsoft.com/appx/manifest/foundation/windows10">
  <Identity Name="Raven.MsixFramework" Publisher="{publisher}" Version="2.7.0.0" ProcessorArchitecture="{arch}" />
  <Properties>
    <Framework>true</Framework>
    <DisplayName>Raven MSIX framework</DisplayName><PublisherDisplayName>Raven</PublisherDisplayName><Logo>Store.png</Logo>
  </Properties>
  <Dependencies><TargetDeviceFamily Name="Windows.Desktop" MinVersion="10.0.17763.0" MaxVersionTested="10.0.19041.0" /></Dependencies>
  <Resources><Resource Language="en-us" /></Resources>
</Package>
"""
TYPES = b"""<?xml version="1.0" encoding="utf-8"?>
<Types xmlns="http://schemas.openxmlformats.org/package/2006/content-types">
  <Default Extension="exe" ContentType="application/octet-stream"/>
  <Default Extension="dll" ContentType="application/x-msdownload"/>
  <Default Extension="png" ContentType="image/png"/>
  <Override PartName="/AppxManifest.xml" ContentType="application/vnd.ms-appx.manifest+xml"/>
  <Override PartName="/AppxBlockMap.xml" ContentType="application/vnd.ms-appx.blockmap+xml"/>
  <Override PartName="/AppxSignature.p7x" ContentType="application/vnd.ms-appx.signature"/>
</Types>
"""


def png(size):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    header = struct.pack(">IIBBBBB", size, size, 8, 2, 0, 0, 0)
    pixels = (b"\0" + b"\x18\x33\x50" * size) * size
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) + chunk(b"IDAT", zlib.compress(pixels)) + chunk(b"IEND", b"")


def der(tag, value):
    size = len(value)
    if size < 128:
        length = bytes([size])
    else:
        encoded = size.to_bytes((size.bit_length() + 7) // 8, "big")
        length = bytes([128 + len(encoded)]) + encoded
    return bytes([tag]) + length + value


def split_der(data, tag):
    if data[0] != tag:
        raise ValueError(f"unexpected DER tag {data[0]:#x}")
    length = data[1]
    start = 2
    if length & 128:
        start += length & 127
        length = int.from_bytes(data[2:start], "big")
    end = start + length
    if end > len(data):
        raise ValueError("truncated DER value")
    return data[start:end], data[end:]


def appx_signature(cms, indirect):
    # CMS wraps the same signed bytes in an octet string. Authenticode's
    # PKCS #7 ContentInfo carries those bytes as SpcIndirectDataContent.
    outer, _ = split_der(cms, 0x30)
    content_type, outer = split_der(outer, 6)
    signed, _ = split_der(outer, 0xa0)
    signed, _ = split_der(signed, 0x30)
    version, signed = split_der(signed, 2)
    algorithms, signed = split_der(signed, 0x31)
    encapsulated, certificates_and_signers = split_der(signed, 0x30)
    indirect_type, wrapped = split_der(encapsulated, 6)
    octets, _ = split_der(wrapped, 0xa0)
    content, _ = split_der(octets, 4)
    if content != indirect:
        raise ValueError("CMS signed the wrong content")
    content_info = der(0x30, der(6, indirect_type) + der(0xa0, der(0x30, content)))
    signed = der(2, version) + der(0x31, algorithms) + content_info + certificates_and_signers
    return b"PKCX" + der(0x30, der(6, content_type) + der(0xa0, der(0x30, signed)))


def take(data):
    tag = data[0]
    _, rest = split_der(data, tag)
    return data[:len(data) - len(rest)], rest


def stamp(cms, openssl, directory):
    # The signature as SignTool /tr leaves it: an RFC 3161 token from the test authority, stamped on a day the signer was valid.
    outer, _ = split_der(cms, 0x30)
    content_type, outer = take(outer)
    signed, _ = split_der(split_der(outer, 0xa0)[0], 0x30)
    fields = []
    while signed:
        field, signed = take(signed)
        fields.append(field)
    signer, _ = split_der(split_der(fields.pop(), 0x31)[0], 0x30)
    parts = []
    while signer:
        part, signer = take(signer)
        parts.append(part)
    sha256 = der(0x30, der(6, bytes.fromhex("608648016503040201")) + der(5, b""))
    imprint = der(0x30, sha256 + der(4, hashlib.sha256(split_der(parts[-1], 4)[0]).digest()))
    info = der(0x30, der(2, b"\1") + der(6, b"\x2a\3\4\1") + imprint + der(2, b"\1") + der(0x18, b"20200103000000Z"))
    token = subprocess.run([openssl, "cms", "-sign", "-binary", "-nodetach", "-cades", "-outform", "DER", "-md", "sha256",
                            "-econtent_type", "1.2.840.113549.1.9.16.1.4", "-signer", directory / "tsa.pem",
                            "-inkey", directory / "tsa.key"], input=info, check=True, stdout=subprocess.PIPE).stdout
    attribute = der(0x30, der(6, bytes.fromhex("2b060104018237030301")) + der(0x31, token))
    signer = der(0x30, b"".join(parts) + der(0xa1, attribute))
    signed = der(0x30, b"".join(fields) + der(0x31, signer))
    return der(0x30, content_type + der(0xa0, signed))


def certificate_for(openssl, directory, name, subject, days, usage, *extra):
    subprocess.run([openssl, "req", "-new", "-x509", "-newkey", "rsa:2048", "-nodes", "-not_before", days[0], "-not_after", days[1],
                    "-subj", subject, "-addext", "basicConstraints=critical,CA:FALSE", "-addext", "keyUsage=critical,digitalSignature",
                    "-addext", f"extendedKeyUsage=critical,{usage}", *extra, "-keyout", directory / f"{name}.key", "-out", directory / f"{name}.pem"],
                   check=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


def sign(openssl, directory, every):
    key = directory / "signer.key"
    certificate = directory / "signer.pem"
    try:
        # The signer expired long ago, as Microsoft's short-lived package certificates do; only its timestamp keeps it valid.
        certificate_for(openssl, directory, "signer", "/CN=Raven MSIX Test", ("20200101000000Z", "20200108000000Z"), "codeSigning")
        # Microsoft's application policies, critical as on its package certificates: Windows reads them, OpenSSL does not know them.
        certificate_for(openssl, directory, "tsa", "/CN=Raven Test Time Stamping", ("20190101000000Z", "20500101000000Z"), "timeStamping",
                        "-addext", "1.3.6.1.4.1.311.21.10=critical,DER:300c300a06082b06010505070308")
        subprocess.run([openssl, "x509", "-in", certificate, "-outform", "DER", "-out", directory / "signer.cer"], check=True)
        sip_id = uuid.UUID("0ac5df4b-ce07-4de2-b76e-23c839a09fd1").bytes_le
        sip = der(0x30, der(2, b"\x01\x01\0\0") + der(4, sip_id) + der(2, b"\0") * 5)
        subject = der(0x30, der(6, bytes.fromhex("2b06010401823702011e")) + sip)
        sha256 = der(0x30, der(6, bytes.fromhex("608648016503040201")) + der(5, b""))
        signatures = []
        for hashes in every:
            indirect = subject + der(0x30, sha256 + der(4, hashes))
            signed = subprocess.run([openssl, "cms", "-sign", "-binary", "-nodetach", "-outform", "DER", "-md", "sha256",
                                     "-econtent_type", INDIRECT_DATA, "-signer", certificate, "-inkey", key],
                                    input=indirect, check=True, stdout=subprocess.PIPE).stdout
            signatures.append((appx_signature(stamp(signed, openssl, directory), indirect), appx_signature(signed, indirect)))
        return signatures
    finally:
        for name in ("signer.key", "signer.pem", "tsa.key"):
            (directory / name).unlink(missing_ok=True)


def contents(entries, **form):
    # The package's files and the digests its signature covers; form is how its block map is written.
    writer = Writer()
    files = []
    for name, payload in entries:
        header, sizes = writer.add(name, payload, False)
        files.append((name, payload, header, sizes))
    blocks = block_map(files, **form)
    writer.add("AppxBlockMap.xml", blocks, False)
    writer.add("[Content_Types].xml", TYPES, False)
    records = bytes(writer.data)
    unsigned = writer.finish()
    hashes = b"APPX"
    for tag, data in ((b"AXPC", records), (b"AXCD", unsigned[len(records):]), (b"AXCT", TYPES), (b"AXBM", blocks)):
        hashes += tag + hashlib.sha256(data).digest()
    writer.data = bytearray(records)
    return writer, records, files, hashes


def package(executable, view, arch, directory, openssl, library):
    manifest = MANIFEST.format(publisher=PUBLISHER, arch=arch).encode()
    writer, records, files, hashes = contents((("app.exe", executable), ("view.exe", view), ("Store.png", png(50)),
                                               ("Tile.png", png(150)), ("Small.png", png(44)), ("AppxManifest.xml", manifest)))
    # A framework package, as the Windows App SDK runtime is one: no application, only files other packages use.
    # Its block map has the hashes of whole files, which the signature covers too: one that does not match its file is refused.
    framework_files = (("Store.png", png(50)), ("raven-framework.dll", library), ("AppxManifest.xml", FRAMEWORK.format(publisher=PUBLISHER, arch=arch).encode()))
    framework, framework_records, _, framework_hashes = contents(framework_files, file_hashes=True)
    spoiled, _, _, spoiled_hashes = contents(framework_files, file_hashes=True, wrong=True)
    (stamped, unstamped), (framework_signature, _), (spoiled_signature, _) = sign(openssl, directory,
                                                                                (hashes, framework_hashes, spoiled_hashes))
    framework.add("AppxSignature.p7x", framework_signature, False)
    (directory / "framework.msix").write_bytes(framework.finish())
    spoiled.add("AppxSignature.p7x", spoiled_signature, False)
    (directory / "framework-spoiled.msix").write_bytes(spoiled.finish())
    central = list(writer.central)
    writer.add("AppxSignature.p7x", unstamped, False)
    (directory / "app-expired.msix").write_bytes(writer.finish())
    writer.data, writer.central = bytearray(records), central
    writer.add("AppxSignature.p7x", stamped, False)
    signed = writer.finish()
    (directory / "app.msix").write_bytes(signed)
    (directory / "app.p7x").write_bytes(stamped)
    tampered = bytearray(signed)
    tampered[files[0][2]] ^= 1
    (directory / "app-tampered.msix").write_bytes(tampered)


def trust(directory, prefix):
    certificate = (directory / "signer.cer").read_bytes()
    folder = Path(prefix) / "msix-trusted-publishers"
    folder.mkdir()
    (folder / (hashlib.sha256(certificate).hexdigest() + ".cer")).write_bytes(certificate)


def run_test(raven, client, directory):
    command = [raven, "--run-process", "--execution=native", "--stdio=inherit", "--timeout-ms=40000", client]

    def run(prefix, mode, *arguments):
        env = dict(os.environ, RAVEN_PREFIX=prefix, SSL_CERT_FILE=str(directory / "tsa.pem"))
        result = subprocess.run([*command, *arguments], env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        print(result.stdout, end="")
        print(f"{mode}: guest exit status {result.returncode}")
        return result.returncode == 0

    with tempfile.TemporaryDirectory(prefix="prefix-", dir=directory) as prefix:
        if not run(prefix, "untrusted package", "--", "--untrusted"):
            return 1
        trust(directory, prefix)
        if not run(prefix, "trusted package and activation"):
            return 1
    # dism.exe adds the package for every user in a prefix of its own.
    with tempfile.TemporaryDirectory(prefix="prefix-", dir=directory) as prefix:
        trust(directory, prefix)
        if not run(prefix, "dism /Add-ProvisionedAppxPackage", "--", "--dism"):
            return 1
    return 0


if __name__ == "__main__":
    if sys.argv[1] == "--run":
        raven, client, directory = sys.argv[2:]
        sys.exit(run_test(raven, client, Path(directory)))
    executable, view, architecture, output, openssl, library = sys.argv[1:]
    output = Path(output)
    output.mkdir(parents=True, exist_ok=True)
    package(Path(executable).read_bytes(), Path(view).read_bytes(), architecture, output, openssl, Path(library).read_bytes())
