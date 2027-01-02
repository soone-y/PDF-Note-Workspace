import PdfNote.NoteLink
import PdfNote.NoteAssist
import PdfNote.NoteNesting
import PdfNote.NoteLexical
import PdfNote.NoteStyle
open PdfNote.NoteEscape

def field (xs : Text) := String.intercalate " " ((xs.length :: xs).map toString)

def sequences : Nat → List Text
  | 0 => [[]]
  | n+1 => [] :: (sequences n).flatMap fun xs =>
      [33, 47, 92, 42, 97, 10].map (· :: xs)

-- All string literals here are BMP. Supplementary characters are supplied
-- directly as two UTF-16 units, not as Lean Unicode scalar values.
def samples := sequences 5 ++
  (List.range 128 ++ [165, 26085, 0xD83D, 0xDE00]).flatMap (fun c =>
    [[33, 47, c, 42], [92, c, 42]]) ++ [[33, 47, 0xD83D, 0xDE00]]

abbrev Doc := Text × Text × Text × String

def document (raw md html : Text) (syntaxInfo := field [0, 0, 0]) : Doc :=
  (raw ++ [10], md ++ [10], html, syntaxInfo)

def protectedDoc (openCh endCh : Nat) (payload left right : Text) : IO Doc := do
  let raw := [openCh] ++ payload ++ [endCh]
  let some (body, []) := splitClose endCh raw.tail | throw (IO.userError "invalid body")
  return document raw ([openCh] ++ body ++ [endCh]) (left ++ htmlText body ++ right)
    (field [openCh, 1, 1 + body.length])

def documents : IO (List Doc) := do
  let mut docs := []
  for s in ["!/*", "!/!", "!/a", "!/日", "!/!/", "!/\\", "!/<", "!/>", "!/&", "!/\"", "!/'", "\\*"] do
    let text := units "p" ++ units s ++ units "z"
    docs := document text (exportText text) (htmlText (visible text)) :: docs
    docs := (← protectedDoc 96 96 text (units "<code>") (units "</code>")) :: docs
    docs := (← protectedDoc 36 36 text (units "<span class=\"math inline\">") (units "</span>")) :: docs
    let some (dest, []) := splitClose 41 (units "dir!/a!/b.md)") |
      throw (IO.userError "invalid destination")
    let link := [91] ++ text ++ [93, 40] ++ dest ++ [41]
    let counts := (List.range (link.length + 2)).map (linkBefore text)
    let offsets := (List.range ((visible text).length + 2)).map (linkOffset text)
    docs := document link
      ([91] ++ exportText text ++ [93, 40] ++ dest ++ [41])
      (units "<a href=\"" ++ htmlText dest ++ units "\">" ++ htmlText (visible text) ++ units "</a>")
      (String.intercalate " " ([ [91, 1, 1 + text.length], dest, counts, offsets ].map field)) :: docs
  return docs.reverse

open PdfNote.Nesting

-- Serialized as kind, start, end, fence width, parent start + 1.
def spanRow (kind : Char) (start stop : Nat) : Text := [kind.toNat, start, stop, 0, 0]

abbrev NestedCase := Text × Text

def styles (names : List Char) (closes : List (Option Char)) : NestedCase := Id.run do
  let mut raw := units "p"
  let mut stack : List Style := []
  let mut rows := []
  for name in names do
    raw := raw ++ [60, name.toNat, 62]
    stack := ⟨name, raw.length⟩ :: stack
    raw := raw ++ units "a"
  for name in closes do
    let (hit, rest) := selectStyle name stack
    if let some s := hit then rows := rows ++ spanRow s.name s.start raw.length
    stack := rest
    raw := raw ++ [60, 47] ++ (name.toList.map Char.toNat) ++ units ">z"
  for s in stack do rows := rows ++ spanRow s.name s.start raw.length
  return (raw, rows)

def fenceRow (f : Fence) (stop : Nat) (closed : Bool) : Text :=
  [(if closed then 'C' else 'O').toNat, f.start, stop, f.width, f.parent]

def containers (opens closes : List Nat) (newline : Text) : NestedCase := Id.run do
  let mut raw := []
  let mut stack : List Fence := []
  let mut rows := []
  for n in opens do
    let parent := stack.head?.elim 0 (fun f => f.start + 1)
    stack := ⟨raw.length, n, parent⟩ :: stack
    raw := raw ++ List.replicate n 58 ++ units " title" ++ newline ++ units "body" ++ newline
  -- A container-looking line in a fenced code block has no structural effect.
  raw := raw ++ units "````txt" ++ newline ++ units "::::::" ++ newline ++ units "````" ++ newline
  for n in closes do
    raw := raw ++ List.replicate n 58 ++ newline
    if let top :: rest := stack then
      let (hit, remaining) := closeFence n top rest
      if let some f := hit then rows := rows ++ fenceRow f raw.length true
      stack := remaining
  raw := raw ++ units "tail"
  for f in stack do rows := rows ++ fenceRow f raw.length false
  return (raw, rows)

def codeRun (outer inner : Nat) (closed : Bool) : NestedCase :=
  let ticks := List.replicate outer 96
  let left := units "p " ++ ticks
  let middle := left ++ units (if closed then "x<b>" else "x")
  let right := middle ++ List.replicate inner 96 ++ units (if closed then "y</>" else "y")
  let raw := right ++ (if closed then ticks else []) ++ units " z"
  let candidates := tickRuns raw left.length
  (raw, (firstClose outer candidates).elim [] (fun c => spanRow 'K' left.length c.pos))

-- Render one or more inner branches followed by a valid outer sibling.
def mathTags (depth branches : Nat) (legacy : Bool) : NestedCase :=
  let opening := units "<math>"
  let closing := units (if legacy then "</>" else "</math>")
  let inner := (List.replicate depth opening).flatten ++ units "x" ++
    (List.replicate depth closing).flatten
  let chain := opening ++ (List.replicate branches inner).flatten ++ closing
  let pair := List.replicate depth Tag.openMath ++ List.replicate depth Tag.closeMath
  let tags := (List.replicate branches pair).flatten ++ [.closeMath, .openMath, .closeMath]
  let row := match scanMath 1 false tags with
    | some (false, [.openMath, .closeMath]) =>
      spanRow (if legacy then 'm' else 'M') opening.length (chain.length - closing.length)
    | some (true, [.openMath, .closeMath]) => spanRow 'E' 0 chain.length
    | _ => [] -- A lost sibling or a failed scan cannot match the C++ ranges.
  let sibling := chain ++ units " + <math>"
  (sibling ++ units "z</math>", row ++ spanRow 'M' sibling.length (sibling.length+1))

def formula (kind : Char) (raw stop : Text) : NestedCase :=
  let cs := mathClosers raw stop
  (raw, (firstClose 2 cs).elim [] (fun c => spanRow kind 2 c.pos))

def mathPair (kind : Char) (op stop : Text) (slashes : Nat) : NestedCase :=
  let prior := op ++ units "x" ++ List.replicate slashes 92
  let raw := prior ++ stop ++ (if slashes % 2 == 1 then units "y" ++ stop else [])
  formula kind raw stop

-- Tag-like text inside protected content must neither close the surrounding
-- styles nor create new ones. Check the styles through their real ends.
def mixed (n : Nat) : NestedCase :=
  let ticks := List.replicate n 96
  let a := units "p<b>a<i>b" ++ ticks
  let b := a ++ units "x</><u>y"
  let c := b ++ ticks ++ units "c\\("
  let d := c ++ units "x</><u>y"
  let e := d ++ units "\\)d"
  let f := e ++ units "</>e"
  (f ++ units "</>z", spanRow 'K' a.length b.length ++ spanRow '(' c.length d.length ++
    spanRow 'i' 8 e.length ++ spanRow 'b' 4 f.length)

def nestedCases : List NestedCase := Id.run do
  let mut cases := []
  for a in ['b', 'u', 'i'] do
    for b in ['b', 'u', 'i'] do
      for c in ['b', 'u', 'i'] do
        for name in [none, some 'b', some 'i', some 'u'] do
          cases := styles [a,b,c] [name, none, none, none] :: cases
  for n in [3,4,5] do
    for k in [3,4,5] do
      for nl in [[10], [13,10]] do
        cases := containers [3,n,5] [k,6,6] nl :: containers [n,4] [k] nl :: cases
  for n in [1,2,3,4,5] do
    cases := mixed n :: cases
    for k in [1,2,3,4,5] do
      if n != k then cases := codeRun n k true :: codeRun n k false :: cases
  for depth in [0,1,2,3,7,15] do
    for branches in [1,3] do
      cases := mathTags depth branches false :: mathTags depth branches true :: cases
  for n in List.range 6 do
    cases := mathPair '$' (units "$$") (units "$$") n ::
      mathPair '(' (units "\\(") (units "\\)") n ::
      mathPair '[' (units "\\[") (units "\\]") n :: cases
  -- The escaped dollar and the first real closer share a candidate pair.
  cases := formula '$' (units "$$x\\$$$") (units "$$") :: cases
  return cases.reverse

namespace LexCases
open PdfNote.Lexical

def mathCase (prefixText src : String) (doc : Bool) : NestedCase :=
  let start := prefixText.length
  let raw := units (prefixText ++ src)
  let expected := match opener src.toList with
    | none => [start]
    | some (n, tag) =>
      let a := tag.attrs
      let lex := [start, start+n, tag.complete.toNat, tag.selfClosing.toNat,
                  a.valid.toNat, a.unknown.toNat, a.display.toNat]
      if !doc then lex else
      let result := placement a prefixText.isEmpty (tag.rest.any eol)
      let body := tag.rest.take (tag.rest.length - "</math>".length)
      let tex := if result == 'E' then [] else (normalize body).map Char.toNat
      lex ++ [result.toNat, (result != 'E' && a.unknown).toNat] ++ tex
  (raw, expected)

def openers : List NestedCase := Id.run do
  let mut cases := []
  for name in ["<math","<MaTh","<maths","<math:","<mat","math"] do
    for ending in ["", ">", "/>", " / >","<b>", "\r\n", " display='x>y", " display=",
        "\tDISPLAY = 'inline'/>tail"," unknown='a>b' display=block>x",
        " display='inline'x=y>", " a=bad=b>", " a=/>", " x='a\nb'>", " @ display=inline>"] do
      for pre in ["","前文"] do
        cases := mathCase pre (name ++ ending) false :: cases
  return cases.reverse

def mathDocs : List NestedCase := Id.run do
  let mut cases := []
  let attrs := ["", " display=inline", " DISPLAY = 'BLOCK'", "\tdisplay=\"INLINE\"",
    " display", " display=other", " display=''", " future", " opt:a-1='a>b, c'", " x=1"]
  for a in attrs do
    for b in attrs do
      for pre in ["", "p "] do
        for body in ["x", "\nx\n", "\r\nx\r\n", "x\ry"] do
          cases := mathCase pre ("<MaTh" ++ a ++ b ++ ">" ++ body ++ "</math>") true :: cases
  -- A quoted display-like string must not count as a second display.
  for a in [" display=inline", " display=block", " display=bad"] do
    for mid in [" data='display=inline >'", " attr", " v=1"] do
      for b in [" display=inline", " display=block", " y=1"] do
        cases := mathCase "" ("<math" ++ a ++ mid ++ b ++ ">x</math>") true :: cases
  return cases.reverse

def attributes : List NestedCase := Id.run do
  let mut cases := []
  for a in ["b","STRONG=1","u=false","i='YES'","lu=0","la=on","s","s=18",
            "font='A, B'","link=\"章 1\"","future=1","u=1"] do
    for b in ["bold=0","em","x=true","s=+2","s","linkunderline=yes","B=false",
              "font=\"a b\"","lu","unknown","u","i=off","f=' A, B '","l=section"] do
      for sepText in [" ",",","\t",", "] do
        let content := a ++ sepText ++ b
        let specs := styleTokens content.length content.toList
        let rows := specs.flatMap fun (k, v) => k.toNat :: v.length :: v.map Char.toNat
        cases := (units ("p<" ++ content ++ ">x</>z"), rows) :: cases
  return cases.reverse

def fence (line : String) : NestedCase :=
  let xs := line.toList
  let (indent, tail) := cut space xs
  let marker := tail.headD ' '
  let (run, rest) := cut (· == marker) tail
  let bounded := standaloneIndent indent
  let container := containerRun indent marker run.length rest
  let code := PdfNote.Lexical.codeRun marker run.length false rest
  let closing := PdfNote.Lexical.codeRun marker run.length true rest
  let start := xs.length - (rest.dropWhile space).length
  let info := trim rest
  let stop := start + info.length
  let fallback := if container then (start, stop) else (0, 0)
  let title := if bounded && (container || code) && !info.any eol then
      ((titles stop info.length info).map (titleChoice fallback)).getD (0,0)
    else (0,0)
  let bounds := if container then [run.length, start, stop] else [0,0,0]
  (units line, bounds ++ [if code then run.length else 0, if closing then run.length else 0,
      if code then marker.toNat else 0, title.1, title.2])

def fences : List NestedCase := Id.run do
  let mut cases := []
  for pre in ["","   ","    ","\t"] do
    for run in ["::",":::","::::","``","```","~~~~"] do
      for text in ["","  ","bare"," note"," title=x"," title=''"," title='a b' ",
        " title=x title=y"," title=\"unfinished"," title='a'suffix","\tlang title=\"例, 1\"",
        " 'title=x'"," title=one\ntwo"," title="] do
        cases := fence (pre ++ run ++ text) :: cases
  return cases.reverse

end LexCases

namespace StyleCases
open PdfNote.Style

def hex6 (n : Nat) : String :=
  String.ofList ([5,4,3,2,1,0].map fun i =>
    "0123456789abcdef".toList[n / 16^i % 16]?.getD '?')

def colours : List NestedCase :=
  let names := palette.flatMap fun (n, aliases) =>
    let rgb := hex6 n
    (aliases.splitOn "|").flatMap (fun a => [a, " \t" ++ a.toUpper ++ "\r\n"]) ++
      [rgb, "#" ++ rgb, "0X" ++ rgb.toUpper]
  let special := ["hicont","Hi-Contrast","HIGHCONTRAST","high-contrast","高コントラスト",
    "","unknown","ｒｅｄ","#fff","#12345g","0x#abcdef","1234567","transparent",
    "red;position:fixed", "012345678901234567890123456789012"]
  (names ++ special).map fun name =>
    (units name, match resolve name with
      | .rgb n => 'R'.toNat :: channels n
      | .contrast => ['H'.toNat,0,0,0]
      | .inheritColour => ['I'.toNat,0,0,0])

def halfText (n : Nat) := toString (n / 2) ++ (if n % 2 == 1 then ".5" else "")

def sizeText : Size → String
  | .absolute n => halfText n
  | .relative n => (if n < 0 then "-" else "+") ++ halfText n.natAbs
  | .invalid s => s

def sizes : List NestedCase := Id.run do
  let mut cases := []
  let changes : List (List Size) := [[], [.absolute 0], [.absolute 1], [.absolute 11],
    [.absolute 12], [.absolute 13], [.absolute 32], [.absolute 511], [.absolute 513],
    [.relative 0], [.relative (-1)], [.relative 1], [.relative 6, .relative 6],
    [.relative (-999), .relative 8], [.relative 999, .relative (-12)],
    [.relative 6, .absolute 32, .relative (-4)], [.invalid "NaN"], [.invalid "inf"],
    [.invalid "12pt"], [.invalid "bad", .relative 4], [.absolute 32, .invalid "x"]]
  for base in [6,16,21,255,256] do
    for (line, run) in [(0,0),(1,0),(0,2),(2,3),(4,0),(0,5),(1,6)] do
      for xs in changes do
        let h := xs.foldl applySize { px := base }
        let px := finish h (max line run)
        let raw := String.intercalate "|" (xs.map sizeText)
        let row := [base,line,run,px,h.specified.toNat,(h.absolute || px != base).toNat]
        cases := (units raw, row) :: cases
        if let [.absolute n] := xs then
          cases := (units (" " ++ halfText n ++ " PX "), row) :: cases
  return cases.reverse

def tag (p : Layer) : String :=
  let attrs := (p.fg.toList.map ("c=" ++ ·)) ++ (p.bg.toList.map ("back=" ++ ·)) ++
    (p.sizes.map (fun n => "s=" ++ sizeText n)) ++ (p.link.toList.map ("l=" ++ ·)) ++
    [if p.bold then "b" else "b=false", if p.italic then "i" else "i=0",
     if p.accent then "la" else "la=false"]
  "<" ++ String.intercalate "," attrs ++ ">"

def flat (s : Effective) (body : String) : String :=
  let (fg, bg) := pixels s
  tag { fg := some (hex6 fg), bg := some (hex6 bg), sizes := [.absolute (2*s.height.px)],
        link := some s.link, bold := s.bold, italic := s.italic } ++ body ++ "</>"

def cssColour (key : String) (c : Colour) : String :=
  match c with
  | .rgb n => key ++ ":#" ++ hex6 n ++ ";"
  | .contrast => key ++ (if key == "color" then ":CanvasText;" else ":Canvas;")
  | .inheritColour => ""

def html (s : Effective) (body : String) : String :=
  "<span style=\"" ++ (if s.bold then "font-weight:bold;" else "") ++
    (if s.italic then "font-style:italic;" else "") ++
    cssColour "color" (if s.accent then .rgb 0x0b57d0 else s.fg) ++
    cssColour "background-color" s.bg ++ "font-size:" ++ toString s.height.px ++ "px;\">" ++
    body ++ "</span>"

-- The reader supplies its own ink and paper for unspecified colours and
-- has a different accent colour. The fixtures never request two OS colours.
def readerColours (s : Effective) : Text :=
  let (fg, bg) := pixels s
  let ink := if s.accent then 0x18455b else fg
  let hasInk := s.accent || s.fg != .inheritColour || s.bg == .contrast
  (hasInk.toNat :: channels ink) ++ ((s.bg != .inheritColour).toNat :: channels bg)

abbrev Cascade := String × String × String × String × Text

def cascade (raw : String) (base middle : Effective) : Cascade :=
  let painted := flat base "A" ++ flat middle "B" ++ flat base "C"
  let exported := html base "A" ++ html middle "B" ++ html base "C"
  let reader := readerColours base ++ readerColours middle ++ readerColours base
  (raw, painted, exported, middle.link, reader)

def cascades : List Cascade := Id.run do
  let mut cases := []
  let inners : List Layer := [
    { fg := some "青", italic := true, link := some "inner" },
    { bg := some "lightgreen", sizes := [.relative 6] },
    { fg := some "unknown", sizes := [.invalid "bad"] },
    { bg := some "bad", bold := true },
    { fg := some "#12xz34", bg := some "unknown", italic := true, sizes := [.relative 4] },
    { fg := some "unknown", bg := some "blue", link := some "inner" },
    { fg := some "green", bg := some "unknown" },
    { fg := some "hicont", bg := some "7f7f7f" },
    { fg := some "highcontrast", bg := some "808080" },
    { bg := some "高コントラスト", link := some "second" },
    { fg := some "赤", accent := true, sizes := [.absolute 36, .relative 4] },
    { sizes := [.relative 6, .relative 6], link := some "inner" }]
  for fg in ["red","000080","薄桃"] do
    for size in [Size.absolute 32, Size.relative 6] do
      let outer : Layer := { fg := some fg, bg := some "薄黄", sizes := [size],
                             link := some "outer", bold := true }
      let base := enter {} outer
      for inner in inners do
        let raw := tag outer ++ "A" ++ tag inner ++ "B</>C</>"
        cases := cascade raw base (enter base inner) :: cases
      -- Equal spans retain declaration order, including repeated relative
      -- changes. A later invalid size cannot clear a valid earlier size.
      let first : Layer := { fg := some "green", bg := some "pink", link := some "first",
                             sizes := [.absolute 40], italic := true }
      for last in inners do
        let combined := (tag first).dropEnd 1 |>.toString
        let raw := tag outer ++ "A" ++ combined ++ "," ++ ((tag last).drop 1).toString ++ "B</>C</>"
        let middle := enter (enter base first) last
        cases := cascade raw base middle :: cases
  let backgrounds : List Layer := [{}, { fg := some "hicont", bg := some "navy" },
    { fg := some "red", bg := some "hicont" }, { fg := some "black" }, { bg := some "pink" }]
  for colours in backgrounds do
    let outer := { colours with link := some "outer", sizes := [.absolute 32] }
    let base := enter {} outer
    let invalid : Layer := { fg := some "unknown", bg := some "unknown" }
    let raw := tag outer ++ "A" ++ tag invalid ++ "B</>C</>"
    cases := cascade raw base (enter base invalid) :: cases
  return cases.reverse

def wideDocs : List NestedCase := Id.run do
  let mut cases := []
  for key in ["ｆｏｎｔ","ｌ","ｃ","ＣＨＡＲ","ｂａｃｋ"] do
    for value in ["赤","ｒｅｄ","Ａ＊Ｂ","０１２","日本 語"] do
      for q in ["＂","＇"] do
        let left := units ("＜" ++ key ++ "＝" ++ q)
        let data := units value
        let right := units (q ++ "＞")
        let body := units "本文＄Ａ１２！"
        let close := units "＜／＞"
        let raw := left ++ data ++ right ++ body ++ close
        let out := project .name left ++ project .data data ++ project .syntaxPart right ++
          project .data body ++ project .syntaxPart close
        cases := (raw,out) :: cases
  for s in ["＄x＄", "＜ｕｎｋｎｏｗｎ＞Ａ＜／ｕｎｋｎｏｗｎ＞", "`＜ｃ＝赤＞Ａ＜／＞`",
            "$Ａ＊Ｂ$", "＃literal", "＜ｍａｔｈ＞x＜／ｍａｔｈ＞"] do
    cases := (units s, units s) :: cases
  return cases.reverse

end StyleCases

namespace AssistCases
open PdfNote.NoteAssist

def actions : List Action :=
  [.applyFormat [] [] [], .applyFormat [] (units "**") (units "**"),
   .applyFormat (units "###### ") (units "<u, c=red>~~***") (units "***~~</>"),
   .bullet, .quote, .escape (units "!/"), .escape [92], .page (units "PDF p.2: 本.pdf")]

def bodies : List Text :=
  [[], units "選択", units "　 \t", [0xd83d,0xde00], [13,10],
   units " 前\t\r\r　後　\r\n", units "*記号*\r\n次\n末", units "\n\n末\r", [13,10,13,10]]

def emit : IO Nat := do
  let mut count := 0
  for (a, i) in actions.zipIdx do
    for (l,r) in [([],[]), (units "左",units "右"), ([13],[10]), (units "文",[])] do
      for s in bodies do
        for d in [[], units "入力", units "*記号*\r\n次\n末"] do
          let first := l.length
          let last := first + s.length
          let (start, stop, consumes) := match a with
            | .escape _ => (first, first, 0)
            | .page _ => (last, last, 0)
            | _ => if d.isEmpty then (first, last, 0) else (last, last, 1)
          let before := l ++ s ++ r
          let after := edit a l (splitLines s) r (splitLines d)
          for (x,y) in [(first,last), (last,first)] do
            IO.println s!"assist {field before} {field after} {field d} {field [i,x,y,start,stop,consumes]}"
            count := count + 1
  return count

end AssistCases

namespace LinkCases
open PdfNote.NoteLink

def emit : IO Nat := do
  let mut count := 0
  let id := units "pdf-42"
  -- Attribute spelling is independent of the parsed sequence used by approve.
  let styles := ["b", "strong, italic, x", "c=red, back=blue, s=20", "u, la, lu,",
    "font='A, l=inside', b", "font=\"日本語, link=foo\", u", "c=red, c=blue, s+2",
    "b, future=1", "d=3, m=1.5, b", "b, i, b", "f='A B', linkaccent, linkunderline"]
  for wide in [false,true] do
    let left := units (if wide then "前＜" else "前<")
    let right := units (if wide then "＞選択＜／＞後" else ">選択</>後")
    let cores := styles ++ (if wide then ["Ｃ＝赤，ｂ", "ｆ＝＂日本語，l=値＂，ｕ，"] else [])
    for spelling in cores do
      for key in ["", ", l=old", ", LINK='既存'", ", L=\"a,b\", link=next"] ++
          (if wide then ["，Ｌ＝＂旧＂"] else []) do
        let prior := [Attribute.style (units spelling) []] ++
          (if key.isEmpty then [] else [.link (units "old")])
        let allowed := approve prior (prior ++ [.link id]) id
        let core := units (spelling ++ key)
        for spaces in [[], [32,9]] do
          let before := left ++ core ++ spaces ++ right
          let after := attach left core spaces right id allowed
          let pos := left.length + core.length
          let close := pos + spaces.length
          for (x,y) in [(1,1),(2,close+3),(close+3,2),(close,close)] do
            let args := [x,y,1,wide.toNat,0,allowed.toNat,pos,close+1+(addition core id).length]
            IO.println s!"link {field before} {field after} {field id} {field args}"
            count := count + 1
  for tag in ["<math>", "<math display=inline>", "<m>", "<h2>", "<b, l=>",
              "<b, link = 'old'>", "<b, font='open>", "<b, l=pdf-42>", "<b, l=old, l=new>"] do
    let raw := units ("前" ++ tag ++ "選択</>後")
    IO.println s!"link {field raw} {field raw} {field id} {field [2,3,1,0,0,0,0,0]}"
    count := count + 1
  for outer in ["<l=outer>", "<u, c=red>", "<font='A, B'>"] do
    let left := units ("前\r\n" ++ outer ++ "<")
    let core := units "b"
    let right := units ">選択</b>残</>後"
    let pos := left.length + core.length
    let args := [pos+3,pos-1,1,0,0,1,pos,pos+1+(addition core id).length]
    let after := attach left core [] right id true
    IO.println s!"link {field (left ++ core ++ right)} {field after} {field id} {field args}"
    count := count + 1
  -- A new link alias must not capture the outer link's named close.
  for (source, pos) in [("前<l=outer><b>A</l>B</b>",11), ("前`<b>code</>`後",3),
                         ("前<b></>後",2), ("前<math><b>A</></math>後",8)] do
    let raw := units source
    IO.println s!"link {field raw} {field raw} {field id} {field [pos,pos,1,0,0,0,0,0]}"
    count := count + 1
  for bad in [[], [0], units "a,b", units "a b", units "a>b", units "a=b", units "a＂b"] do
    let raw := units "前<b>選択</>後"
    IO.println s!"link {field raw} {field raw} {field bad} {field [2,3,1,0,0,0,0,0]}"
    count := count + 1
  -- Outside a raw opener, the palette supplies a standalone link.
  for (raw, x, y, mode, clro, asciiOnly, pos, space) in
      [(units "前選択後",3,1,1,0,0,1,true), (units "前<b>選択</>",2,5,0,0,0,4,false),
       (units "前<b>選択</>",7,8,1,0,0,6,true), (units "前\\<b>後",3,3,1,0,0,3,false),
       (units "前!/<b>後",4,4,1,1,0,4,false), (units "前＜ｂ＞後",2,2,1,1,1,2,true),
       ([13,10,65],1,2,1,0,0,0,false), ([0xd83d,0xde00,65],1,2,1,0,0,2,true)] do
    let extra := (if space then [32] else []) ++ units "<l=pdf-42>点</>"
    let args := [x,y,mode,clro,asciiOnly,2,pos,pos+space.toNat]
    IO.println s!"link {field raw} {field (insertAt raw extra pos)} {field id} {field args}"
    count := count + 1
  return count
end LinkCases

def main : IO Unit := do
  let docs ← documents
  for xs in samples do
    let ws := widths xs
    let counts := (List.range (xs.length + 2)).map (before ws)
    let offsets := (List.range (ws.length + 2)).map (offset ws)
    IO.println s!"units {field xs} {field (visible xs)} {field ws} {field counts} {field offsets}"
  for (raw, md, html, info) in docs do
    IO.println s!"doc {field raw} {field md} {field html} {info}"
  for (raw, rows) in nestedCases do
    IO.println s!"nested {field raw} {field rows}"
  let groups := [("mathlex", LexCases.openers), ("mathdoc", LexCases.mathDocs),
                 ("attrs", LexCases.attributes), ("fence", LexCases.fences)]
  for (kind, cases) in groups do
    for (raw, expected) in cases do
      IO.println s!"{kind} {field raw} {field expected}"
  let counts := String.intercalate " " (groups.map fun entry => toString entry.2.length)
  for (raw, expected) in StyleCases.colours do
    IO.println s!"colour {field raw} {field expected}"
  for (raw, expected) in StyleCases.sizes do
    IO.println s!"size {field raw} {field expected}"
  for (raw, flat, html, target, reader) in StyleCases.cascades do
    IO.println s!"cascade {field (units raw)} {field (units flat)} {field (units html)} {field (units target)} {field reader}"
  for (raw, expected) in StyleCases.wideDocs do
    IO.println s!"wide {field raw} {field expected}"
  for i in List.range 64 do
    let raw := (List.range 1024).map (· + 1024*i)
    let expected := raw.map PdfNote.Style.punctuation ++ raw.map PdfNote.Style.nameUnit
    IO.println s!"fold {field raw} {field expected}"
  let styles := [StyleCases.colours.length, StyleCases.sizes.length, StyleCases.cascades.length,
                 StyleCases.wideDocs.length, 64]
  let styleCounts := String.intercalate " " (styles.map toString)
  let assists ← AssistCases.emit
  let links ← LinkCases.emit
  IO.println s!"end {samples.length} {docs.length} {nestedCases.length} {counts} {styleCounts} {assists} {links}"
