# winless: the six modes, one grammar  (draft spec for the author to read; becomes a section of winless(1))

Aim: an experienced vi user is never surprised.  Where winless differs from vi it says so below,
with the reason, and it differs in as few places as it can.

## The shape

Three BASE modes (what the window is for) and three SUB-modes (what you are doing inside one):

| Mode | Kind | The window is for | The bar shows |
|---|---|---|---|
| NORMAL | base | reading and editing a text | `-- NORMAL --` |
| REVIEW | base | going through changes I propose, as an editor does | `-- REVIEW 12/87 --` |
| FORM | base | answering my questions | `-- FORM 4/18 --` |
| INSERT | sub | typing text into the file | `-- INSERT --` |
| VISUAL | sub | selecting text | `-- VISUAL --`, `-- VISUAL LINE --` |
| ANNOTATE | sub | typing a note, a comment, or your own wording (not file text) | `-- ANNOTATE --` |

Esc leaves a sub-mode and returns to the window's base mode (NORMAL, REVIEW or FORM).  In a base
mode Esc only clears a half-typed command.  `q` never leaves a mode by accident: it is `:q`.

## Keys that mean the same in every mode

- Movement: `h j k l`, arrows, `w b e`, `0 $`, `gg G`, `{ }`, counts (`5j`), `Ctrl-d Ctrl-u Ctrl-f Ctrl-b Ctrl-e Ctrl-y`.
- `/pat` `?pat`, `n` `N`: search, and next/previous.  `n` / `N` always mean "the next / previous
  thing of the kind this mode walks": a match (NORMAL), an undecided change (REVIEW), a question (FORM).
- `]a` `[a`: next / previous note (any mode that shows notes).  `]r` `[r` any change, `]u` `[u`
  unanswered question.
- `:` command line: `:w` write (NORMAL: the file; REVIEW: finish, apply the accepted changes and
  write; FORM: submit), `:q` leave (keeps everything), `:wq`, `:q!` leave and discard, `:set`,
  `:help`, `F1`.
- `u` undo, `Ctrl-r` redo.  `Ctrl-w w` moves between the text and the bottom pane (vim's window key).
- A one-purpose text box (a comment, a note, your own wording, an answer) ends with Enter,
  Shift-Enter makes a new line.

## NORMAL  (as shipped; nothing taken away)
All of vim as winless has it: operators `d c y`, `p`, `x`, `r`, `J`, `.` not yet, `:s`, `i a I A o O`
into INSERT, `v V` (and `Ctrl-v`, which is the same as `v`) into VISUAL, `gr` asks a model to
address your notes and opens REVIEW with its answer.

## INSERT  (as shipped)
The panel at the bottom; `Ctrl-Enter` applies; Esc cancels.  Unchanged, so nothing shipped breaks.

## VISUAL  (as shipped, plus the marks)
`v V` / mouse, `o` swaps the ends, `y d x c p`, Esc, `gv`.  Marking a selection for me:
`a` add a note (into ANNOTATE: what you want, in your own words), `s` slop (a word on why is
optional), `K` keep untouched.  `n` stays an alias of `a`.
*Differs from vim:* `a` does not start a text object (`vap`, `vaw`), because `a` is "annotate".
The text objects vim has in visual mode are not supported; `ip` `iw` etc. still work after an
operator in NORMAL (`dip`, `ciw`).

## ANNOTATE
A small box in the bottom pane.  Enter saves and ends; Shift-Enter new line; Esc discards.
Reached from VISUAL (`a`, `s`), from REVIEW (`Space`, `c`), and from FORM (`a` on a question).
*Differs from vim INSERT:* Esc discards instead of keeping the text, because a note saved by
accident is worse than one you retype.  The one exception is FORM, where the answer is live:
see below.

## REVIEW  (the editor's mode: I propose, you decide)
Opened by a program (`winless propose FILE`) or by `gr`.  The text is shown unchanged with each
change I propose underlined and tinted blue (the current one barred in the margin; accepted green,
dropped grey, awaiting my reply amber).  The bottom pane, a quarter of the window, shows the
replacement with the changed words picked out, why, the source, and the discussion.
`n` `N` next / previous UNDECIDED change (wrapping); `]r` `[r` any change; `j k` etc. read.
- `Enter` accept.  `y` accept (as shipped).
- `d` drop: keep the original.
- `Space` comment or rebut (ANNOTATE); I read it, answer in the thread, and may change the
  proposal; the pane redraws and it is yours again.
- `c` your own wording (ANNOTATE, prefilled with my text); Enter accepts that wording.
- `u` undo the last decision.  `t` filter by category (fact, figure, xref, tone, defect, cut, gap,
  source); `P` the changes that could not be applied.
- `o` or `Tab` or `Ctrl-w w`: between text and pane.  In the pane `j k Ctrl-d Ctrl-u gg G` scroll
  it; `Enter Space d c n N` act on the current change as in the text; Esc returns to the text.
- `v V` then `a s K` still mark text for me.
- `:w` finish (apply what is accepted as one undo step, write, commit only if the file was clean),
  `:q` leave and resume later (decisions are saved), `:review cancel` throw the review away,
  `:accept all [category]` (asks first), `:set panelines N`.
*Differs from NORMAL:* the text-changing keys (`d c y p x r J o O i I A :s`) are off while
reviewing, because `d` and `c` mean drop and own wording and `o` switches pane; every change goes
through a decision.  `:review off` returns to NORMAL for free editing, decisions kept.
*Changed from the shipped review:* Esc no longer cancels it, `q` no longer rejects, `Y` is gone
(use `:accept all`), because one review should obey one grammar.  Recorded in NEWS.

## FORM  (I ask, you answer)
Two levels, so that scrolling is never lost:
- SCROLL level (the default): `j k`, arrows, `n N`, `Ctrl-d Ctrl-u`, `gg G` move between questions
  and the page follows; `]u [u` next / previous unanswered; digits `1-9` choose an option
  without entering the question.  `Enter` or `Tab` or `l` or `i` enters the question (WIDGET
  level); `a` goes straight to its comment box; `:w` or `s` submit; `:q` cancel (`q q` as shipped).
- WIDGET level, inside one question: `Tab` / `Shift-Tab` / arrows / `j k` walk its options and
  then its text or comment box (the box is entered by arriving at it); `Space` ticks or chooses
  and stays; `Enter` chooses the highlighted option and LEAVES the whole question; `Esc` leaves
  the whole question too; both return to SCROLL level at once, so keyboard scrolling resumes
  immediately.  In a text box `Enter` leaves (Shift-Enter new line) and `Esc` leaves keeping
  the text.
*Differs from ANNOTATE:* in a form the answer is saved as you type (a quarter of a second after
each change), so Esc has nothing to discard and keeps the text.  This is the only place Esc keeps.

## Where winless differs from vi, in one list
1. Esc returns to the window's base mode, which is REVIEW or FORM in those windows, not always NORMAL.
2. REVIEW switches the text-changing keys off and gives `d c o Space Enter y n` their review meanings.
3. In VISUAL `a` annotates, so vim's visual text objects `a?` are not available.
4. A note's box discards on Esc (a form's answer keeps).
5. `Space` is the second action on an item (tick, comment), not "right one character"; page down
   is `f`, `Ctrl-f`, `PageDown`.
6. `q` is `:q`, and does not record a macro (macros do not exist).
