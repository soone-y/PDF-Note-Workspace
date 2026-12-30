param([ValidateSet('ja','en')][string]$Locale='ja', [switch]$WithEditorTests)
$ErrorActionPreference='Stop'
Push-Location (Join-Path $PSScriptRoot '../../..')
try {
    $dir="out/slide-native/$Locale"
    New-Item -ItemType Directory -Force $dir | Out-Null
    & python -B tools/localization/prepare_locale_catalog.py --source src --ja locales/ja.json --en locales/en.json --locale $Locale --localized "locales/$Locale.json" --output "$dir/locale_catalog.generated.h" --report "$dir/fallback.json" --catalog-stamp "$dir/catalog.stamp" --usage-stamp "$dir/usage.stamp.json"
    if ($LASTEXITCODE) { throw 'Locale generation failed' }
    $flags=@('-DSLIDE_EDITOR_STANDALONE','-std=c++20','-Wall','-O1','-DUNICODE','-D_UNICODE','-DNOMINMAX','-D_WIN32_WINNT=0x0A00','-Isrc',"-I$dir",'-Ithird_party/pdfium/include',"-DPDF_NOTE_LOCALE_EN=$([int]($Locale -eq 'en'))")
    $objects=@()
    foreach ($src in 'src/theme/built_in_theme.cpp','src/core/localization.cpp','src/slide_editor/slides.cpp','src/slide_editor/editor.cpp') {
        $obj="$dir/$([IO.Path]::GetFileNameWithoutExtension($src)).o"
        & g++ @flags -c $src -o $obj
        if ($LASTEXITCODE) { throw "Compile failed $src" }
        $objects+=$obj
    }
    & g++ -municode -mwindows -static @objects third_party/pdfium/lib/pdfium.dll.lib -lgdi32 -lcomdlg32 -lshell32 -lole32 -luuid -lbcrypt -o "$dir/slide_editor.exe"
    if ($LASTEXITCODE) { throw 'Link failed' }
    Copy-Item third_party/pdfium/bin/pdfium.dll $dir
    if ($WithEditorTests) {
        . ./tests/scripts/test_build_cache.ps1
        Invoke-TestBuild -Name "slide_native_editor_$Locale" -RepoRoot "$PWD" -Compiler (Get-Command g++).Source `
            -Sources @('tests/unit/slide_native_editor_tests.cpp') -CxxFlags ($flags + @('-I.')) `
            -LinkArguments @('-municode','-static',"$dir/slides.o","$dir/built_in_theme.o","$dir/localization.o",
                'third_party/pdfium/lib/pdfium.dll.lib','-lgdi32','-lcomdlg32','-lshell32','-lole32','-luuid','-lbcrypt') `
            -Output "$dir/editor_tests.exe"
    }
} finally {
    Pop-Location
}
