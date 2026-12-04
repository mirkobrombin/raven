#!/usr/bin/env python3
"""Tests of winmd.Metadata against the pinned Windows metadata windows-rs distributes: identifiers, interfaces, members, signatures,
enumeration values and structure fields of types whose shape the public documentation gives."""

from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import downloads
import winmd

REVISION = "58217a690d6256ee229044a174de67d72d28bc35"
URL = f"https://raw.githubusercontent.com/microsoft/windows-rs/{REVISION}/crates/libs/default/Windows.winmd"
SHA256 = "734989decbeedd83d514794b5d4cc2a94edf735d18b7b5d24b7a76443e8826b5"


class WindowsMetadata(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.directory = tempfile.TemporaryDirectory()
        path = downloads.fetch(URL, Path(cls.directory.name) / "Windows.winmd", SHA256, "Windows metadata")
        cls.types = {definition.full_name: definition for definition in winmd.Metadata(path).types()}

    @classmethod
    def tearDownClass(cls):
        cls.directory.cleanup()

    def test_interface_identifier_and_members(self):
        element = self.types["Windows.UI.Xaml.IUIElement"]
        self.assertTrue(element.is_interface)
        self.assertEqual(element.guid, "676d0be9-b65c-41c6-ba40-58cf87f201c1")
        opacity = [method for method in element.methods if method.name in ("get_Opacity", "put_Opacity")]
        self.assertEqual([(method.semantics, str(method.returns), [str(kind) for _, kind in method.parameters]) for method in opacity],
                         [("getter", "f64", []), ("setter", "void", ["f64"])])

    def test_class_base_and_interfaces(self):
        element = self.types["Windows.UI.Xaml.UIElement"]
        self.assertFalse(element.is_interface)
        self.assertEqual(element.extends, "Windows.UI.Xaml.DependencyObject")
        self.assertIn("Windows.UI.Xaml.IUIElementOverrides", element.interfaces)

    def test_generic_instance_in_signature(self):
        lights = next(method for method in self.types["Windows.UI.Xaml.IUIElement5"].methods if method.name == "get_Lights")
        self.assertEqual(str(lights.returns), "Windows.Foundation.Collections.IVector`1<Windows.UI.Xaml.Media.XamlLight>")

    def test_enumeration_values(self):
        values = {name: value for name, _, value in self.types["Windows.UI.Xaml.Visibility"].fields if name != "value__"}
        self.assertEqual(values, {"Visible": 0, "Collapsed": 1})

    def test_structure_fields(self):
        fields = [(name, str(kind)) for name, kind, _ in self.types["Windows.UI.Xaml.Thickness"].fields]
        self.assertEqual(fields, [("Left", "f64"), ("Top", "f64"), ("Right", "f64"), ("Bottom", "f64")])

    def test_delegate_signature(self):
        handler = self.types["Windows.UI.Xaml.RoutedEventHandler"]
        self.assertEqual(handler.guid, "a856e674-b0b6-4bc3-bba8-1ba06e40d4b5")
        invoke = next(method for method in handler.methods if method.name == "Invoke")
        self.assertEqual([(name, str(kind)) for name, kind in invoke.parameters],
                         [("sender", "object"), ("e", "Windows.UI.Xaml.RoutedEventArgs")])


if __name__ == "__main__":
    unittest.main()
