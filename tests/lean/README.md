# Lean 4 で検証する

開発用の Lake プロジェクト。通常検査と公開前検査に必要。配布アプリの実行には不要。Lean 同梱のライブラリだけを使う。
作成者: Codex（Windows / PowerShell、2026-12-20）

## 日常の使い方

リポジトリ直下から PowerShell で実行する。

```powershell
Set-Location tests/lean
lean --version
lake build
code .
```

VS Code の公式拡張機能 Lean 4 で [AnnotationHistory.lean](PdfNote/AnnotationHistory.lean) を開き、
証明の `by` や `simp` にカーソルを置くと、その位置のゴールを確認できる。
個人の試行にはこのディレクトリの `Scratch.lean` を使える。Git と既定のビルド対象から除外している。
次の例を貼り付け、`lake env lean Scratch.lean` で実行すると、追加した 2 件がまとめて取り消される。

```lean
import PdfNote
open PdfNote.History

def start : State Nat := ⟨[1], [], []⟩
#eval undo (append start [2, 3] true) true
#check redo_after_undo
```

共有する証明は `PdfNote/` に置き、[PdfNote.lean](PdfNote.lean) に import を追加して `lake build` を実行する。
警告はエラーとして扱う。未完成の証明を `sorry` で通さず、新しい公理の導入や警告の無効化も避ける。

## 自動実行

- `build.ps1` は Lake があるときに `lake build PdfNote` を実行する。失敗するとビルドを停止する。
  Lake がない場合は警告してアプリのビルドを続行する。削除専用の実行は対象外。
- `tests/scripts/run_repo_checks.ps1` は通常実行と `-SkipBuild` の両方で `Lean Verification` を実行する。
  全証明と実データを確認し、Lake 未導入や入力欠落も失敗とする。`-OnlyStep` を指定した実行は部分検査になる。
- `publish.ps1` では事前検査と全件検査の両方でこの項目の合格が必要。
  開発リポジトリの CI では、Python の差分選択とは独立したジョブで毎回実行する。
- 検査には開発リポジトリの公開対象一覧を使う。公開用スナップショットだけで証明を確認する場合は
  `tests/lean` で `lake build` を実行する。

リポジトリ直下から検査項目を単独で実行し、結果と時間を `out/logs/repo_checks` に記録できる。

```powershell
./tests/scripts/run_repo_checks.ps1 -SkipBuild -OnlyStep 'Lean Verification'
```

## 検査結果・文書・配布物の照合

リポジトリ直下で次のコマンドを実行する。

```powershell
python -B tests/lean/check_inventory.py
python -B tools/release_checks/dependency_security_gate.py
```

[Checks.lean](PdfNote/Checks.lean) では、全件合格の必要条件、同じパスの二重確保の禁止、
必須項目が各1件あることを証明する。パスの確保は CreateNew が原子的で、確保後に外部から
削除されない前提。PowerShell の実行結果は tests/python/test_check_failure_contracts.py で別途検査する。

[check_inventory.py](check_inventory.py) は日英の空でない Markdown の相対パス、help.cpp の文書名、
第三者告知の冒頭段落の版、審査記録、配布検査の必須ファイル一覧を読み、Lean の命題として照合する。
公開対象一覧に各言語のビルド入力が1回ずつあることと、紹介文書の索引が概要と各詳細へのリンクを
過不足なく1回ずつ持つことも検査する。従来の Python 単体テスト2件をここに移した。
MD4C と MicroTeX のコミットは告知に合わせて先頭7桁を使う。抽出処理、翻訳の意味、ライセンスの
法的な充足性は証明の対象外。実際の配布フォルダーと ZIP の内容は release_license_gate.py で検査する。

## 検証範囲

### CLRO ノートのエスケープと Markdown 出力

[NoteEscape.lean](PdfNote/NoteEscape.lean) の `preserves_text` は、通常本文の任意の UTF-16 符号単位列について、CLRO のエスケープを解いた結果と、Markdown 用に変換してからエスケープを解いた結果が一致することを証明する。
`!/!/` は `\!/` に変換され、どちらも `!/` になる。行末の `!/` はそのまま残る。

対象は [エスケープの判定と復号](../../src/note/note_markdown_escape.h) と [Markdown 出力](../../src/note/note_parser.cpp) のエスケープ変換規則。コード・数式・リンク先などの領域判定、他の構文との干渉、画面表示、C++ とモデルの一致は証明の範囲外。実装側の対応例は [ノート解析の単体検査](../unit/note_parser_tests.cpp) にある。

### ノートの構文、表示位置、C++ との照合

[NoteSyntax.lean](PdfNote/NoteSyntax.lean) では次の性質を証明する。

- 通常本文をエスケープ規則で分割すると、各部分の長さは正で、合計は原文長、個数は復号後の UTF-16 符号単位数になる。
- 表示位置から原文位置に変換して戻すと、末尾を上限として元の表示位置に戻る。エスケープ途中の原文位置ではその文字をまだ数えない。
- インラインリンクでは先頭の表示位置を開き角括弧の直前に対応させる。表示位置の往復が成立し、原文でラベル末尾からリンク先へ選択を伸ばしても表示文字数は増えない。
- 閉じ記号を含まない本体と閉じ記号、後続文字列を順に渡すと、最初の閉じ記号で本体と後続文字列を分離できる。
- HTML 用に文字参照へ変換した本文には、生の `<` と `>` が残らない。

通常の `Note Parser Tests` では既存の単体検査に続き、[Lean の生成例](NoteVectors.lean)を [C++ の比較処理](../unit/note_lean_comparison.h) に渡す。単独実行にはリポジトリ直下で次を使う。

```powershell
./tests/scripts/run_note_parser_tests.ps1 -LeanComparison
```

`!`、`/`、`\`、`*`、`a`、LF からなる長さ 0〜5 の全列と、ASCII 全域・円記号・日本語・サロゲートを含む例で、復号、消費長、星印のエスケープ判定、原文と表示の双方向の位置を比較する。本文、インラインコード、数式、リンクでは実際の解析器に入力し、Markdown 全文と HTML の該当断片を照合する。

[解析器](../../src/note/note_parser.cpp) はエスケープした記号を解析用のコピーで同じ長さの文字に置き換え、原文の位置を保つ。出力が一致しても範囲のずれは見逃し得るため、コード本文・数式本文・リンクラベルの開始と終了、数式の内容、リンク先も照合する。[位置変換](../../src/note/note_visible_text.cpp) はクリック位置と選択文字列の対応に使う。リンクではラベルだけを数え、リンク先を含む原文の全位置と表示側の全位置で照合する。

### 入れ子と複数文字の区切り

[NoteNesting.lean](PdfNote/NoteNesting.lean) は記法ごとに閉じ方を分ける。検査では [解析結果](../../src/note/note_model.h) の種類と原文上の開始・終了位置を、重複を保って順不同で照合する。

| 対象 | Lean で証明する性質 | C++ との照合例 |
| --- | --- | --- |
| 明示的な装飾 | `</>` は最も内側を閉じる。名前付きの終了は最も近い同名の装飾だけを外し、該当しなければ何も変えない | 太字・斜体・下線の3段、同名の反復、交差する閉じ方、余分な終了タグ |
| コンテナ | コロンだけの行が内側の開始本数に届かなければ全段を保持し、届けば1段だけ閉じる | 親の開始位置、本数、閉じ忘れと原文末尾、コードブロック内のコロン、LF と CRLF |
| インラインコードと数式 | 候補列から指定の長さで保護されていない最初の候補を選ぶ。なければ未検出になる | バッククォートの連続長1〜5、対応なし、装飾内のコード・数式、`$$`・`\)`・`\]` の直前のバックスラッシュの偶奇、ドル記号の重なり |
| 数式タグ | 対応の取れた内側のタグ列に任意の深さと分岐があっても、外側の終了までを入れ子として拒否し、後続を残す | `</math>` と `</>`、最大16段、1枝と3枝、`NOTE-E-MATH-TAG` の範囲、直後の正常な数式 |

証明の前提は字句や候補の識別が済んでいること。比較用の Lean コードはバッククォート列と1行の数式の終了候補を原文から探す。装飾・コンテナ・数式タグでは構造から原文と期待範囲を組み立て、C++ に原文を渡す。属性の全組み合わせ、暗黙の見出し、MD4C 全体、画面上の字形や選択操作は対象外。有限の照合は C++ 全体の等価性証明ではない。`Lean Verification` 単独では C++ の比較は実行しない。

### 字句解析と属性の組み合わせ

[NoteLexical.lean](PdfNote/NoteLexical.lean) は数式・装飾・フェンスで異なる区切り方をモデル化する。[字句解析](../../src/note/note_syntax_lexical.cpp) の読み取り結果と [文書解析](../../src/note/note_parser.cpp) での採否を分けて検査する。上記の `Note Parser Tests` に含まれる。

| 対象 | Lean で証明する性質 | C++ との照合内容 |
| --- | --- | --- |
| 数式の開始タグ | 認識したら未完でも5文字以上進み、入力末尾を越えない。対応する引用符までの値を保持する | 名前の境界、読み取り終了位置、完結・自己終了、属性の妥当性、未知属性、表示指定 |
| 数式の属性と配置 | 重複した `display` は無効。正しい未知属性は表示指定を変えない。行内の複数行と文章中のブロック指定を拒否する | 2〜3属性の組み合わせを含む入力で、採否、種別、本文範囲、警告・エラーの範囲、改行を正規化した TeX 全文 |
| 装飾 | `s` 単独は取り消し線、空でない値付きは文字サイズ。無効を表す真偽値から装飾を追加しない | 太字・斜体・下線・リンク・フォントなどの種別、順序、重複、値、原文範囲。空白・タブ・カンマと引用符を組み合わせる |
| フェンス | コロン列と情報文字列の間には区切りが必要。コードの終了行は情報文字列を持たない。重複した明示タイトルには既定名を使わない | 開始・終了の判定、記号と本数、情報とタイトルの範囲、字下げ、空の値、引用符の不整合 |

数式本文では CRLF と単独 CR を LF にそろえ、前後の改行を含めて保持する。Lean では CR のない本文が変わらず、正規化を繰り返しても同じ結果になることを証明する。位置の照合には変換前の原文を使う。

この追加検査の文字列は1文字が UTF-16 の1符号単位になる基本多言語面に限定する。装飾は単一の開始タグ内の代表的な属性を扱い、色の解決や描画時のサイズ補正は含めない。各規則の証明と有限の入力による照合を、字句解析器全体の等価性証明とは区別する。

### 色、文字サイズ、書式の優先順位と全角記法

[NoteStyle.lean](PdfNote/NoteStyle.lean) の規則を [NoteVectors.lean](NoteVectors.lean) で具体化し、[C++ の書式検査](../unit/note_lean_style.h) で照合する。通常の `Note Parser Tests` に含まれる。

| 対象 | Lean で証明する性質 | 実装と照合する内容 |
| --- | --- | --- |
| [色](../../src/note/note_markup_color.h) | 6桁の16進数は24ビットに収まり、RGB 分解後に元の数値に戻る。高コントラストの文字色は黒か白になる | 日英の色名と別名、大小文字、数値、未知の値、背景輝度の境界、リンク強調色の優先 |
| [文字サイズ](../../src/note/note_render_final_style.cpp) | 有効な明示指定後は補正を繰り返しても6〜256pxに収まる。明示指定は見出し倍率に優先する | 0.5px刻みの丸め、上下限、相対・絶対指定の順序、無効値、見出しの段階、明示指定と基準フォントの上書きの違い |
| [書式の適用順](../../src/note/note_render_source_plan.cpp) | 太字・斜体を内側へ引き継ぐ。内側のリンク先と有効な色が優先される。サイズ指定は外側から順に適用する | `A` と `C` に外側、`B` に内側の装飾を適用し、同一タグ内の重複も検査する。リンク先、メモリ上の GDI 描画、HTML の各文字の CSS を比較する |
| [全角構文](../../src/note/note_clro_markdown.h) | 構文・名前・データの役割が同じなら再変換しても結果は変わらず、長さと属性値を保つ | 2種類の文字変換関数を全65,536符号単位で照合する。文書例では通常の CLRO、半角限定、Markdown で、装飾範囲と変換ON・OFFの出力、原文保持を確認する |

**未知の色は文字色・背景色ごとに無視する。** [GDI 描画](../../src/note/note_render_final_gdi_painter.cpp)、[読み取り専用ビューア](../../src/readonly_viewer/reader_math.cpp)、[HTML 出力](../../src/note/note_export.cpp) は共通の `OverlayNoteMarkupColor` を使う。Lean の `ignore_unknown_anywhere` は、任意の指定列の途中に未知の色を挿入しても結果が変わらないことを証明する。色指定がなければ各出力先の既定色を使い、高コントラスト指定は前景と背景がそろってから解決する。ビューアは各表示区間の文字色・背景色と未指定状態を照合する。

画素比較では、Lean が各文字に割り当てた色・サイズ・書式を明示した参照文書と、入れ子の原文を同じ GDI 環境で描画する。比較対象は書式解決の結果で、フォントの字形そのものや実機画面の見え方は証明しない。前景・背景とも高コントラストの場合の OS 選択色、任意の浮動小数点入力、文書全体の構文認識の等価性も対象外。

### ノートの入力アシスト

[NoteAssist.lean](PdfNote/NoteAssist.lean) は、選択の前後と改行を含む各行を UTF-16 符号単位の列として扱う。`selection_preserved` は選択範囲の前後がそのまま残り、その間に選択文字が順序どおり残ることを証明する。`note_preserved` は編集前の全文が編集後の部分列になることを、`draft_inserted` は入力欄を使う操作で選択文字の後に入力内容も順序を保って残ることを証明する。

部分列だけでは余分な文字の挿入を検出できないため、[照合検査](../unit/note_lean_comparison.h) では [C++ の編集範囲と記法生成](../../src/note/note_input_assist.cpp) を使い、置換位置、入力欄の使用有無、編集後の全文を比較する。逆方向の選択、空行、行末の改行、全角空白、サロゲートペアも含む。Lean と C++ はそれぞれ原文から行を分割する。Lean では CR・LF・CRLF が混在しても各行を連結すると元に戻ることも証明する。RichEdit の改行変換や取り消し、挿入失敗時の入力欄は UI 自動検査で別に確認する。

### PDF リンク作成中のタグ更新

[NoteLink.lean](PdfNote/NoteLink.lean) では、任意の有効な UTF-16 挿入位置で、追加分を除くと全文と選択文字を正確に復元できることを証明する。リンクがあれば追記を拒否し、承認した属性列は元の順序・値を保って末尾にリンクを一つだけ追加する。元の属性表記と末尾の空白も保持する。`scopes_recovered` は、挿入位置より後ろの端点だけを移動した属性列から元の範囲を復元できることを証明する。

[編集位置の決定](../../src/note/note_link_markup.cpp) と [属性解析](../../src/note/note_parser.cpp) を [照合検査](../unit/note_lean_comparison.h) で呼ぶ。原文のタグへの追記前に、C++ は変更前後の文書全体で既存の属性範囲を検査する。内側のタグが外側の `</l>` を先に閉じてしまう場合も中止する。照合側では追記成功例の文書を解析し直し、属性の種類・値・順序・適用範囲とリンク先を比較する。入力例の属性分類は Lean に与える。任意の構文に対する解析器の等価性、RichEdit の動作、PDF 側の保存はこの証明に含まれない。

### スライド切り出しの枠調整と保存

[SlideEditor.lean](PdfNote/SlideEditor.lean) は、検査済みの配置から始めて、編集・一括適用・取り消し・生成・閲覧を任意の順で繰り返しても、保存できる生成結果が現在の配置に一致し、各枠が用紙内に収まることを証明します。枠の幅と高さの下限はそれぞれ用紙の幅と高さの 1% です。

一括適用では、選択枠を動かさず、他の各枠に同じ辺ごとの差分を一度だけ加えます。適用先が一つでも範囲外になる場合は、配置・履歴・生成結果を維持します。

座標は共通の単位で整数化しています。保存は既存の出力を置換せず、検証と新規作成の成功時だけ公開するモデルです。C++ の浮動小数点演算、PDFium の描画、OS のファイル操作は証明の対象外です。`src/slide_editor/` の実装については `tests/unit/slide_native_editor_tests.cpp` で丸め誤差による境界違反や拒否時の状態保持も検査します。

### 巨大ファイルの位置計算

[FileRange.lean](PdfNote/FileRange.lean) は [file_range.h](../../src/readonly_viewer/file_range.h) の `OffsetAt` と `PositionOf` を扱う。
位置を 0〜1000 に制限した後の式について、64 ビットの積と和があふれないこと、端数を含むバイト位置が正しいことを示す。
逆変換では二分探索が最大 10 回で正しい位置を返すことを、空ファイルと末尾を越える指定も含めて検証する。

式や探索方法を試すときは `tests/lean` で `lean -DwarningAsError=true PdfNote/FileRange.lean` を実行する。
C++ の変更時には、リポジトリ直下で `python -B tests/python/test_readonly_file_range.py` も実行する。
実装との一致、文字列解析、読込上限、バイト表示、誤った実装を検査が拒否することは C++ 側で確認する。

### 復旧画面

[復旧画面の履歴](../../src/recovery/annotation_history.h) の追加、Undo、Redo をモデル化した。
表示順を保ち、C++ のスタック末尾を Lean のリスト先頭に対応させる。
保存失敗時の全状態の復元、実行可能な Undo と Redo の往復、空でない追加の成功時の Redo 履歴破棄を検証する。

ID 割り当て済みの注釈を入力とし、メモリ確保と容量検査の成功を仮定する。
履歴単体のモデルでは保存結果を真偽値で与える。実ファイル、例外、通常の PDF 編集画面、C++ とモデルの一致は証明の範囲外。
履歴の変更時には [CheckAnnotationHistory](../unit/recovery_model_tests.cpp) とモデルを照合し、
リポジトリ直下で `./tests/scripts/run_recovery_model_tests.ps1` も実行する。

[保存手順](PdfNote/StoreProtocol.lean) は [復旧処理](../../src/file_output/file_output_stage_recovery.cppinc) の通常保存を次の6段階で表す。

1. 新しい版を書く。
2. 置換元の予約記録を作る。
3. 直前の確定記録を、予約番号とともに予備に残す。
4. 複製を更新する。
5. 予約記録を `candidate.head` に置き換える。ここで新しい版が確定する。
6. 予備記録を新しい版に更新する。

`crash_safe` は、各段階の直後に中断し任意のファイルが読み取れなくなっても、確定前なら直前の内容、確定後なら新しい内容を返すか、自動復旧を停止することを示す。
`crash_live` は、全ファイルが読めて、複製がこの手順によるものなら停止せずに該当する内容を返すことを示す。
`repeatable` と `own_step` は、次の保存に必要な条件が中断後も保たれることを確認する。
[履歴との接続](PdfNote/Recovery.lean) では、追加・Undo・Redo 後の表示と読み戻した内容を比較する。
保存先の照合は、正規化した PDF パス、注釈の保存先、PDF ハッシュを一つの識別値とした別の判定として扱う。

[旧形式の移行と例外処理](PdfNote/StoreRecovery.lean) では次の性質を確認する。

- 移行は空の pin を作り、版を書き、pin に記録を入れ、確定記録に置き換え、予備を更新する。
  `migration_before` は確定前の中断で旧形式の読み取り結果が変わらないことを示す。
  確定後は `migration_after` と `load_sound` が適用できる。全ファイルが読めれば、移行前から読めた内容をどの段階でも復旧できる（`migration_live`）。
- 例外時は、複製が今回の書き込みと一致し直前の記録を確認できた場合に修復を試みる。
  `repair_safe` と `repair_live` は修復自体の失敗も扱い、修復時と再開時のロックを分ける。
  `repair_restores` は置換失敗後に読み書きできれば、確定記録が消えて予備だけが残った場合も複製が元に戻ることを示す。
- `stale_retry` は古い予備が残り、直前の内容が複製にしかない反例を扱う。照合済みの複製を別の版として確保してから再保存すれば、確定前に古い予備へ逆戻りしない。

[同時保存と外部操作](PdfNote/StoreConcurrency.lean) は、同じ復旧先を開いている複数の処理を扱う。

- `interleaving` はロック保持中に別の処理の保存試行が任意の回数・順序で割り込んでも、所有者だけが書いた状態と一致することを示す。`concurrent_external` はそこに中断と再開前の外部操作を組み合わせる。
- 同じステージの処理は Windows の名前付きミューテックスを共有する。`busy` は別の所有者がいる間の試行が保存状態を変えないことを示す。`attempt_preserves` はロック取得後の保存を中断しても、次の処理に必要な確定記録の条件が保たれることを示す。
- `stale_blocked` は先に確定した記録が開いたときと異なれば、古い画面が後から保存しても変更できないことを示す。`damaged_stale_blocked` はその間に下記の外部操作が入る場合も扱う。
- 既存の確定記録がある状態で通常保存を始めるときに `candidate.required` を残す。`external_crash` は各中断点から再開までに版や複製の削除・差し替え、予約の削除、確定記録や予備記録の片方または両方の削除があっても、目印が残れば正しい内容を返すか停止することを示す。内容をすべて失った場合の復元は保証しない。
- 目印も消されると、旧形式と未確定の複製を区別できない場合がある。外部から有効な記録を差し替えたり、確定済みの予約ファイルを復活させたりする操作も対象外。末尾の反例でこの限界を確認できる。
- ロックの取得と解放は OS の機能を前提とし、処理ごとに所有者を区別する。実装の追加の拒否条件は省略している。ロックに従わない別のアプリが最終照合と置換の間に介入する場合は扱わない。

**前提と限界**

- 通常保存の各書き込みと置換は原子的で、同じ復旧先への書き込みは直列に実行されるとする。通常保存の第1段階に入る前に確定記録と同じ内容の版を少なくとも一つ確保する。
  版、pending、pin に使われている番号と、予備記録が予約中の番号は避ける。保存中に外部からファイルを削除する場合は扱わない。
- ハッシュの衝突はなく、ハッシュが一致した版は復号とラベル検証に成功すると仮定する。読み取り可否は再開時にファイルごとに固定する。
- 内容は正規化して扱う。実際のバイト列の変換、初回の新規作成、PDF の再選択、実機の電源断は証明の範囲外。
- Lean は C++ の変更を自動的には取り込まない。式・手順を試すときは `tests/lean` で `lake build` を使い、実装変更時はモデルと照合し、次の実装検査も実行する。

リポジトリ直下で `./tests/scripts/run_stage_recovery_session_tests.ps1 -Locale ja` を実行し、
別プロセスとのロック競合、古い画面からの保存、外部での削除・差し替え、複製からの復旧、PDF の再選択を検査する。

### PDF の部分描画と回転

[PagePaint.lean](PdfNote/PagePaint.lean) は [ページ描画範囲](../../src/pdf_view/page_paint.h) と [ページ回転](../../src/core/page_rotation.h) の整数モデルを扱う。

- 現在ページの枠は外側へ 2 ピクセルずらし、幅 3 ピクセルのペンで描く。外周を含む余白を 4 ピクセルとする。`frame_visible` は更新領域とその範囲に共通の画素があれば、ページを描画対象から外さないことを示す。`safe_edges` は丸め後に受理した座標で余白を含めても 32 ビット符号付き整数に収まることを示す。
- `inverse_turn` と `round_trip` は 90 度単位の任意の回転数について、逆回転数の計算が小さい範囲に収まり、整数座標が元に戻ることを示す。
- 浮動小数点の丸め誤差や実際のペンの描画範囲は証明に含めない。`./tests/scripts/run_page_rotation_tests.ps1` で GDI の全面描画と外周の 1 画素ずつの部分描画を照合し、PDFium の回転・注釈描画も検査する。

### PDF の非同期描画とキャッシュ

[AsyncRender.lean](PdfNote/AsyncRender.lean) は [描画結果の反映](../../src/pdf_view/layout_cache.cppinc) をページごとにモデル化する。ページ画像と文字の描画情報には別々の要求番号を持たせる。番号は成功・失敗のどちらでも一度だけ消費する。

- `no_revival` と `superseded`、`evicted` は、要求の差し替えや破棄後に再要求・完了通知・文書切り替えが任意の順序で続いても、古い結果が表示内容や失敗記録を変えないことを示す。
- `cache_hit` は別のサイズを要求した後に元のキャッシュへ戻った場合を扱う。`old_generation` と `wrong_rotation` は世代・回転の不一致を、`current` は有効な要求の成功・失敗と重複通知を扱う。画像の失敗時には直前の表示を保持する。
- モデルは新規要求ごとに番号が増え、結果に元の番号が保持されることを前提とする。C++ は番号の上限で新規発行を止める。スレッドの実行時間、OS のファイル同一性、PDFium の画素、再試行までの時間は証明に含めない。
- `tests/scripts/run_pdf_worker_render_tests.ps1` は描画結果、キャンセル、例外、同名ファイルへの差し替えを検査する。`scripts/build/build_workspace.ps1 -UiAutomation` で検査用アプリをビルドし、`tests/scripts/run_ui_automation_fault_tests.ps1 -OpenWorkOnly` で実際の描画を一時停止して完了と破棄の順序を検査する。

### 通信・情報損失・書き込み先・引数の境界

[ネットワークパスの判定](PdfNote/NetworkPath.lean) は [path_safety.h](../../src/core/path_safety.h) の `IsUncPathString` を扱う。

- `accepted_local` は、判定を通ったパスを文字どおりに読んでも、Windows が `.` と `..` を解決した後で読んでも、ドライブかボリュームに留まることを示す。`server_refused` は区切りが `\` と `/` のどちらでも、混在していても、サーバー名の前で拒否することを示す。
- 末尾の例は、以前の判定が `//server/share`、`\\?\Unc\…`、`\\.\C:\..\UNC\…` などを通していたことを示す。
- `join_hides` は、実行フォルダーなどと結合した後では判定できないことを示す。この環境の標準ライブラリは UNC を相対パスとみなすため、結合すると `D:\サーバー名\…` という別のローカルパスになる。判定は結合前の文字列に対して行う。
- ネットワークドライブの割り当て、リンク先がネットワークにある再解析ポイント、判定を呼ばない経路、ブラウザー連携は証明の範囲外。

[ファイル置換の失敗](PdfNote/AtomicReplace.lean) は [atomic_write.h](../../src/core/atomic_write.h) の `AtomicReplaceFile` を扱う。

- `crash_keeps_copy` は、置換の試行が何回どの順で失敗し、どこで中断しても、保存先か一時ファイルのどちらかに完全な内容が残ることを示す。`failure_keeps_copy` は、退避フォルダーへ移せない場合も後始末で最後の一つを消さないことを示す。
- `ReplaceFileW` が保存先を失わせて失敗する場合と、試行の合間に別のアプリが保存先を作る場合を含む。`oldRetire` の例は、以前の後始末では両方を失い得たことを示す。
- 一時ファイルは置換前に書き終えて flush 済みとする。後始末の確認と削除の間に別のアプリが保存先を消す場合、ディスクの故障は扱わない。

[書き込み先の境界](PdfNote/WriteBoundary.lean) は [workspace_write_boundary.h](../../src/core/workspace_write_boundary.h) を扱う。`allowed_write` は、`.` と `..` を解決してワークスペースの中を指す書き込みが許可されたなら、実際の書き込み先もその中にあることを示す。
`created_inside` は、授業フォルダーのようにアプリが作るフォルダーが、設定の `classesDir` の値にかかわらず、ワークスペースか登録済みの外部フォルダーの中に限られることを示す。
確認と書き込みの間にリンクが作られる場合、8.3 形式の短い名前などの別名、ワークスペースの外は扱わない。

[起動引数](PdfNote/CommandLine.lean) は [windows_command_line.h](../../src/core/windows_command_line.h) を扱う。`round_trip` と `no_injection` は、引用符・空白・バックスラッシュを含む値でも、受け取り側で一つの引数に戻り、別の引数を追加できないことを示す。NUL を含む値と、この関数を使わない起動箇所は範囲外。

[ファイル移動と中断後の復旧](PdfNote/MoveRecovery.lean) は [document_source_protection.h](../../src/core/document_source_protection.h) の `Rename` と、[file_ops_move_rename.cppinc](../../src/workspace/file_ops_move_rename.cppinc) の移動の復旧を扱う。

- `moves_keep` は、移動をどこで中断し、その後どう戻しても、始める前にあった内容がどこかに残ることを示す。`move_keeps` は、存在確認の後に別のアプリが移動先を作った場合も含む。
- `crash_recovers` は、他のアプリの変更がなければ、中断した移動を見分けて元に戻せることを示す。`reverse_is_own` は、記録した内容と一致するファイルだけを戻すことを示す。
- 末尾の例は、以前使っていた `std::filesystem::rename` が、後から現れたファイルを消していたことを示す。
- リンクの書き換え、識別台帳の更新、取引記録の書き込み、別のドライブへの移動の途中での中断は扱わない。

変更時はリポジトリ直下で `run_document_source_protection_tests.ps1`、`run_path_safety_tests.ps1`、`run_atomic_write_tests.ps1`、`run_workspace_write_boundary_tests.ps1`（いずれも `./tests/scripts/`）を実行する。
パスは Windows の `GetFullPathNameW`、引数は `CommandLineToArgvW` の実際の結果と、短い組み合わせを総当たりで照合する。

## 環境を再作成する場合

[Elan](https://github.com/leanprover/elan/releases) を導入後、PowerShell と VS Code を再起動する。
`lean` が見つからない場合はユーザー PATH の `%USERPROFILE%\.elan\bin` を確認する。
このディレクトリで次を実行する。初回のツール取得には通信が必要。

```powershell
elan toolchain install (Get-Content ./lean-toolchain)
code --install-extension leanprover.lean4
lake build
```

版は [lean-toolchain](lean-toolchain) で固定する。更新時は新しい版で証明を再確認する。
別の作業用プロジェクトは任意の親フォルダーで `lake new MyProofs lib` を実行して作成できる。
