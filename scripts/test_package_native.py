#!/usr/bin/env python3
"""Tests of the source materials package-native.py bundle asks for: every component CI configures (.github/scripts/components.sh
options) either has an entry in release_materials.py, which lists its source archive, or is exempt by its terms. A component added to
the options without either makes the nightly's Bundle step fail after the whole CI has passed; this check fails at once instead."""

import importlib.util
import os
from pathlib import Path
import re
import subprocess
import unittest

ROOT = Path(__file__).resolve().parents[1]


def load(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


package_native = load("package_native", ROOT / "scripts" / "package-native.py")
release_materials = load("release_materials", ROOT / ".github" / "scripts" / "release_materials.py")


def ci_cache():
    """The cache values CI's build configures its components with."""
    output = subprocess.check_output(["bash", str(ROOT / ".github" / "scripts" / "components.sh"), "options"],
                                     env=dict(os.environ, COMPONENTS="/opt/ci/components"), text=True)
    return dict(re.fullmatch(r"-D([^=:]+)(?::[^=]+)?=(.*)", line).groups() for line in output.splitlines() if line)


class Materials(unittest.TestCase):
    def test_ci_components_have_materials_or_exemption(self):
        covered = {key for keys in release_materials.KEYS.values() for key in keys}
        missing = package_native.required_materials(ci_cache()) - covered
        self.assertEqual(missing, set(), "configured by components.sh but neither listed in release_materials.py nor exempt")

    def test_xaml_needs_no_source_archive(self):
        cache = {"RAVEN_XAML_COMPONENT_DIR": "/c/xaml", "RAVEN_XAML32_COMPONENT_DIR": "/c/xaml32", "RAVEN_INSTALLER_COMPONENT_DIR": "/c/i"}
        self.assertEqual(package_native.required_materials(cache), {"RAVEN_INSTALLER_COMPONENT_DIR"})

    def test_unset_components_need_nothing(self):
        cache = {"RAVEN_INSTALLER_COMPONENT_DIR": "", "RAVEN_DXVK_PE64_DIR": "RAVEN_DXVK_PE64_DIR-NOTFOUND"}
        self.assertEqual(package_native.required_materials(cache), set())


if __name__ == "__main__":
    unittest.main()
