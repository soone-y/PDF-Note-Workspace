from pathlib import Path
import re
import unittest


PATCH_DIR = Path(__file__).resolve().parents[2] / "third_party/libreoffice/custom_build/patches"


class LibreOfficeCustomPatchTests(unittest.TestCase):
    def test_generated_skia_patch_is_complete_and_keeps_official_declaration(self):
        outer = (PATCH_DIR / "0044-fix-skia-interface-macro-on-windows.patch").read_text(encoding="utf-8")
        marker = "+++ b/external/skia/windows-avoid-interface-macro.patch.1\n"
        creation = outer.split(marker, 1)[1].splitlines()
        count = re.fullmatch(r"@@ -0,0 \+1,(\d+) @@", creation[0])
        self.assertIsNotNone(count)
        additions = creation[1:]
        self.assertTrue(all(line.startswith("+") for line in additions))
        self.assertEqual(len(additions), int(count.group(1)), "Outer patch must not truncate its generated patch")
        nested = [line[1:] for line in additions]
        self.assertEqual(nested[:2], [
            "--- a/src/gpu/vk/vulkanmemoryallocator/VulkanAMDMemoryAllocator.cpp",
            "+++ b/src/gpu/vk/vulkanmemoryallocator/VulkanAMDMemoryAllocator.cpp",
        ])
        hunk = re.match(r"@@ -\d+,(\d+) \+\d+,(\d+) @@", nested[2])
        self.assertIsNotNone(hunk)
        body = nested[3:]
        self.assertTrue(all(line.startswith((" ", "+", "-")) for line in body))
        self.assertEqual(sum(line.startswith((" ", "-")) for line in body), int(hunk.group(1)))
        self.assertEqual(sum(line.startswith((" ", "+")) for line in body), int(hunk.group(2)))
        self.assertNotIn("VulkanAMDMemoryAllocator.h", "\n".join(nested))
        self.assertEqual(sum(line.startswith("+") and "vinterface" in line for line in body), 3)
        self.assertNotIn("vkInterface", "\n".join(nested))

    def test_native_windows_skia_binary_mode_preserves_msys_condition(self):
        patch = (PATCH_DIR / "0048-use-binary-skia-patches-on-native-windows.patch").read_text(encoding="utf-8")
        self.assertIn("+ifneq ($(strip $(MSYSTEM)$(filter WNT,$(OS))),)", patch)
        self.assertIn("gb_UnpackedTarball_set_patchflags,skia,--binary", patch)

    def test_non_gnu_jpeg_visibility_is_empty_not_exported(self):
        patch = (PATCH_DIR / "0049-define-libjpeg-hidden-on-non-gnu-compilers.patch").read_text(encoding="utf-8")
        self.assertIn('+#else\n+#define HIDDEN\n', patch)
        self.assertIn(' #define HIDDEN  __attribute__((visibility("hidden")))', patch)
        self.assertNotIn("dllexport", patch)

    def test_upstreamed_patches_are_withdrawn_and_numbers_reserved(self):
        # LibreOffice 26.8 bundles MD4C 0.6.0 with the allocation cleanup fixes
        # (0050) and guards the OpenCL heuristic itself (0045).
        self.assertEqual(list(PATCH_DIR.glob("0045-*.patch")), [])
        self.assertEqual(list(PATCH_DIR.glob("0050-*.patch")), [])
        for patch in PATCH_DIR.glob("*.patch"):
            text = patch.read_text(encoding="utf-8")
            self.assertNotIn("external/md4c/", text, patch.name)
            self.assertNotIn("opencl/source/openclwrapper.cxx", text, patch.name)

    def test_mdds_equality_patch_moves_body_without_changing_it(self):
        outer = (PATCH_DIR / "0053-inline-mdds-flat-segment-tree-equality-for-msvc.patch").read_text(encoding="utf-8")
        self.assertIn("+    external/mdds/msvc-inline-flat-segment-tree-equality.patch.1 \\\n", outer)
        marker = "+++ b/external/mdds/msvc-inline-flat-segment-tree-equality.patch.1\n"
        creation = outer.split(marker, 1)[1].splitlines()
        count = re.fullmatch(r"@@ -0,0 \+1,(\d+) @@", creation[0])
        self.assertIsNotNone(count)
        self.assertTrue(all(line.startswith("+") for line in creation[1:]))
        self.assertEqual(len(creation) - 1, int(count.group(1)), "Outer patch must not truncate its generated patch")
        nested = [line[1:] for line in creation[1:]]
        hunks = [i for i, line in enumerate(nested) if line.startswith("@@ ")]
        self.assertEqual(len(hunks), 2)
        bodies = []
        for index, start in enumerate(hunks):
            match = re.match(r"@@ -\d+,(\d+) \+\d+,(\d+) @@", nested[start])
            self.assertIsNotNone(match)
            end = hunks[index + 1] - 3 if index + 1 < len(hunks) else len(nested)
            body = nested[start + 1:end]
            self.assertEqual(sum(line.startswith((" ", "-")) for line in body), int(match.group(1)))
            self.assertEqual(sum(line.startswith((" ", "+")) for line in body), int(match.group(2)))
            bodies.append(body)
        added = [line[1:].strip() for line in bodies[0] if line.startswith("+")]
        removed = [line[1:].strip() for line in bodies[1] if line.startswith("-")]
        # The in-class body must equal the removed out-of-class body.
        self.assertEqual([line for line in added[1:] if line], [line for line in removed[2:] if line])
        self.assertIn("bool operator==(const flat_segment_tree& other) const noexcept(nothrow_eq_comparable_v)", added[0])

    def test_tight_cjk_fonts_keep_leading_unscaled(self):
        patch = (PATCH_DIR / "0054-keep-yu-font-leading-unscaled.patch").read_text(encoding="utf-8")
        self.assertIn("+    sal_uInt16 GetLeading(SwViewShell const* pSh, const OutputDevice& rOut);\n", patch)
        self.assertIn("+    return aFntAccess.Get()->GetFontLeading(pSh, rOut);\n", patch)
        self.assertIn("+                const sal_uInt16 nTightHeight = ((nHeight - nLeading) * 108) / 100 + nLeading;\n", patch)
        self.assertIn("+                    = ((nAscent - nAscentLeading) * 108) / 100 + nAscentLeading;\n", patch)
        self.assertIn("-            sal_uInt16 nAdjustedHeight = (nHeight * (bTightCjkFont ? 108 : 127)) / 100;\n", patch)
        self.assertIn("+            sal_uInt16 nAdjustedHeight = (nHeight * 127) / 100;\n", patch)
        self.assertIn("+#if !defined(MACOSX) // the ascent includes the leading, see SwFntObj::GetFontAscent\n", patch)

    def test_libxml2_http_patch_is_withdrawn_and_number_reserved(self):
        # libxml2 2.15 removed its HTTP client; nanohttp.c only holds ABI stubs.
        self.assertEqual(list(PATCH_DIR.glob("0017-*.patch")), [])
        self.assertEqual(list(PATCH_DIR.glob("0042-*.patch")), [])
        for patch in PATCH_DIR.glob("*.patch"):
            self.assertNotIn("external/libxml2/ExternalProject_libxml2.mk", patch.read_text(encoding="utf-8"), patch.name)

    def test_xmlsec_utf8_flag_targets_official_libxml_cflags(self):
        patch = (PATCH_DIR / "0003-xmlsec-msvc-utf8.patch").read_text(encoding="utf-8")
        self.assertIn('-\t\t\tcflags="$(SOLARINC) $(LIBXML_CFLAGS)" \\\n', patch)
        self.assertIn('+\t\t\tcflags="/utf-8 $(SOLARINC) $(LIBXML_CFLAGS)" \\\n', patch)
        self.assertNotIn("bin.msvc", patch)
        self.assertEqual(sum(line.startswith(("+", "-")) and not line.startswith(("+++", "---")) for line in patch.splitlines()), 2)

    def test_media_listener_guards_url_change(self):
        # 26.8 declares m_xPlayerListener only with HAVE_FEATURE_AVMEDIA; the
        # remaining use in mediaPropertiesChanged needs the same guard.
        patch = (PATCH_DIR / "0046-guard-media-listener-when-avmedia-disabled.patch").read_text(encoding="utf-8")
        self.assertIn("+#if HAVE_FEATURE_AVMEDIA\n         m_xImpl->m_xPlayerListener.clear();\n+#endif\n", patch)
        self.assertEqual(patch.count("+#if HAVE_FEATURE_AVMEDIA\n"), 1)
        self.assertEqual(patch.count("+#endif\n"), 1)
        self.assertEqual(sum(line.startswith(("+", "-")) and not line.startswith(("+++", "---")) for line in patch.splitlines()), 2)

if __name__ == "__main__":
    unittest.main()
