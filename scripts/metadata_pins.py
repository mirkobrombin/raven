"""The Windows metadata files Raven's generators read, as the windows-rs project distributes them (MIT OR Apache-2.0, used under MIT),
pinned to one revision: (address, sha256) of each."""

REVISION = "58217a690d6256ee229044a174de67d72d28bc35"
SOURCE = f"https://raw.githubusercontent.com/microsoft/windows-rs/{REVISION}/crates"
WINDOWS = (f"{SOURCE}/libs/default/Windows.winmd", "734989decbeedd83d514794b5d4cc2a94edf735d18b7b5d24b7a76443e8826b5")
MICROSOFT_UI = (f"{SOURCE}/tools/reactor-metadata/winmd/Microsoft.UI.winmd", "f70326853a3244cbdc647e690e538d1769752136df8548dacb2e0f8c804327b1")
