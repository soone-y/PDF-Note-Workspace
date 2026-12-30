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

    def test_direct_numbering_indent_precedes_style_indent(self):
        patch = (PATCH_DIR / "0055-prefer-direct-numbering-indent-over-style.patch").read_text(encoding="utf-8")
        self.assertIn('+                    nFallback = m_pImpl->getCurrentNumberingProperty(u"IndentAt"_ustr);\n+                    if (nFallback == 0)\n', patch)

    def test_trailing_space_shading_is_painted_in_pdf_export(self):
        patch = (PATCH_DIR / "0056-shade-trailing-spaces-in-pdf-export.patch").read_text(encoding="utf-8")
        self.assertIn("+    if (bPDFExport && m_bShowUnderline)\n+        rInf.DrawBackBrush(*this);\n", patch)

    def test_hanging_punctuation_is_painted_after_a_full_line(self):
        patch = (PATCH_DIR / "0057-paint-hanging-punctuation-at-full-lines.patch").read_text(encoding="utf-8")
        self.assertIn("+               ( pNext && pNext->IsHangingPortion() ) ||\n", patch)

    def test_punctuation_compression_follows_word(self):
        patch = (PATCH_DIR / "0058-compress-punctuation-like-word.patch").read_text(encoding="utf-8")
        self.assertIn('+    if (sStringValue == "compressPunctuation")\n+        m_nCharacterCompressionType = 1;\n', patch)
        self.assertIn("+    const SwTwips nAccepted = 30 * nPunctuation * nGap / nCount;\n", patch)
        self.assertIn("+    return std::min({ nCompressible, nAccepted, nEm - 1 }) - nCompressed;\n", patch)
        self.assertIn("+                    nLast /= 20000; // up to 50%\n", patch)

    def test_word_hanging_and_list_indents(self):
        patch = (PATCH_DIR / "0059-resolve-word-hanging-and-numbering-indents.patch").read_text(encoding="utf-8")
        self.assertIn('getIndentFallback(eId, u"IndentAt"_ustr)', patch)
        self.assertEqual(patch.count('getIndentFallback(eId, u"FirstLineIndent"_ustr)'), 2)
        self.assertIn('return getCurrentNumberingProperty(rName);', patch)
        self.assertIn('return getNumberingProperty(nId, GetListLevel(pStyle), rName);', patch)
        self.assertIn('else if (bLeftChSet && !bFirstChSet)', patch)
        self.assertIn('stLeftCh.First -= nFirst * 72.0 / (2540.0 * fPoints);', patch)

    def test_pdf_decorations_use_the_in_line_spaces(self):
        patch = (PATCH_DIR / "0060-export-trailing-space-decorations.patch").read_text(encoding="utf-8")
        self.assertIn('if (bPDFExport && m_bShowUnderline)', patch)
        self.assertIn('+        rInf.DrawBorder(*this);', patch)
        self.assertIn('pFont->GetUnderline() != LINESTYLE_NONE', patch)
        self.assertIn('pFont->GetStrikeout() != STRIKEOUT_NONE', patch)
        self.assertIn('+            rInf.DrawText(*this, rInf.GetLen());', patch)

    def test_adjacent_punctuation_stays_within_run_and_compression_limit(self):
        patch = (PATCH_DIR / "0061-allow-adjacent-punctuation-to-share-space.patch").read_text(encoding="utf-8")
        self.assertIn('i + TextFrameIndex(1) < nIdx + nMaxLen', patch)
        self.assertIn('IsClosingPunctuation(a) && IsCompressiblePunctuation(b)', patch)
        self.assertIn('if (bOpening && nPairs % nEm && nOrdinary > 0)', patch)
        self.assertIn('std::min<sal_Int64>(nCompressible, nAllowed)', patch)

    def test_word_paragraph_import_keeps_script_and_indent_guards(self):
        patch = (PATCH_DIR / "0062-import-word-asian-paragraph-settings.patch").read_text(encoding="utf-8")
        self.assertIn("LN_CT_PPrBase_kinsoku", patch)
        self.assertIn('u"ParaIsForbiddenRules"_ustr', patch)
        self.assertIn("m_bAutoSpaceDE || rContext->m_bAutoSpaceDN", patch)
        self.assertIn("IsOOXMLImport() ? nIntValue != 0 : nIntValue == 0", patch)
        self.assertIn("bFirstChSet && stFirstCh.First < 0 && IsOOXMLImport()", patch)
        self.assertIn("stFirstCh.First * fRun * 2540.0 / 72.0", patch)

    def test_word_spacing_and_breaks_stay_scoped_to_cjk(self):
        patch = (PATCH_DIR / "0063-match-word-cjk-line-breaks-and-spacing.patch").read_text(encoding="utf-8")
        self.assertIn("DocumentSettingId::BALANCE_SPACES_AND_IDEOGRAPHIC_SPACES", patch)
        self.assertIn("m_aSub[SwFontScript::CJK].SetFixKerning", patch)
        self.assertIn("nStart == nIdx && rInf.GetFont()->GetActual() == SwFontScript::CJK", patch)
        self.assertIn("GetRealScriptOfText(rText, nStart - 1) == css::i18n::ScriptType::ASIAN", patch)
        self.assertIn("rInf.GetIdx() > rInf.GetLineStart() ? rInf.GetIdx() : m_nCutPos", patch)
        self.assertIn("m_cFill == '.' && GetWhichPor() == PortionType::TabRight", patch)
        self.assertIn("if (nDots > 0)", patch)

    def test_word_decorations_respect_borders_and_fixed_line_spacing(self):
        patch = (PATCH_DIR / "0064-align-word-shading-and-emphasis-dots.patch").read_text(encoding="utf-8")
        self.assertIn("pViewOptions->IsPDFExport()", patch)
        self.assertIn("drawing::FillStyle_SOLID", patch)
        self.assertIn("!rBox.GetLeft() && !rBox.GetRight()", patch)
        self.assertIn("FontEmphasisMark::Dot", patch)
        self.assertIn("nAmpRatio == 1 && !m_pCurr->IsDummy()", patch)
        self.assertIn("pSpace->GetLineSpaceRule() == SvxLineSpaceRule::Auto", patch)

    def test_grid_shading_keeps_continuations_and_matching_fills_connected(self):
        patch = (PATCH_DIR / "0065-fit-gridded-paragraph-shading.patch").read_text(encoding="utf-8")
        self.assertIn("IsInDocBody() && !pText->IsFollow()", patch)
        self.assertIn("GetParaGrid().GetValue()", patch)
        self.assertIn("!GetPrev() || !lcl_compareFillAttributes(", patch)
        self.assertIn("!pGrid->GetRubyHeight() && aRect.Height() >= pGrid->GetBaseHeight()", patch)
        self.assertIn("aRect.Top(aRect.Top() + std::min<SwTwips>", patch)

    def test_japanese_dots_use_cell_width_and_retain_fractional_spacing(self):
        patch = (PATCH_DIR / "0066-position-japanese-emphasis-dots.patch").read_text(encoding="utf-8")
        self.assertEqual(patch.count("aLang, lcl_CJKSpacing(rInf),"), 3)
        self.assertIn("nSpaceSum / double(SPACING_PRECISION_FACTOR)", patch)
        self.assertIn("!rInf.GetWidth() && rInf.GetLen() == TextFrameIndex(1)", patch)
        self.assertIn("rInf.GetShell()->GetViewOptions()->IsPDFExport()", patch)
        self.assertIn("c == 0x3001 || c == 0x3002", patch)
        self.assertIn("!bVertical && fAngle == 0 && fXScale == 1", patch)
        self.assertIn("m_aFont.GetLanguage() == LANGUAGE_JAPANESE", patch)
        self.assertIn("!(nEmphMark & FontEmphasisMark::PosBelow)", patch)
        self.assertIn("nWidthClass == U_EA_WIDE || nWidthClass == U_EA_FULLWIDTH", patch)
        self.assertIn("std::min(pGlyph->newWidth(), pGlyph->origWidth())", patch)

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
