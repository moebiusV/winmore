# winmore: the six modes, one grammar  (draft spec for the author to read; becomes a section of winmore(1))

Aim: an experienced vi user is never surprised.  Where winmore differs from vi it says so below,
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
- `]x` `[x`: the bracket keys go to the next / previous THING of kind x, the way vim's own `]s`
  (misspelling), `]c` (diff change), `]m` (method) and `]z` (fold) do.  Ours: `]a` `[a` note
  (annotation), `]c` `[c` change (vim's diff-mode meaning, and REVIEW is a diff), `]u` `[u`
  unanswered question.  None of these three letters is used by vim.  Navigation lives in the
  brackets; actions keep their one-letter keys only where vim has no meaning for the key in that mode.
- `:` command line: `:w` write (NORMAL: the file; REVIEW: finish, apply the accepted changes and
  write; FORM: submit), `:q` leave (keeps everything), `:wq`, `:q!` leave and discard, `:set`,
  `:help`, `F1`.  `F1` is help in every mode and the bar always ends with `F1 help` (and `?
  help` in FORM and in lists, where `?` is not a search); in NORMAL and REVIEW `?` stays vim's
  backward search.
- `u` undo, `Ctrl-r` redo.  `Ctrl-w w` moves between the text and the bottom pane (vim's window key).
- A one-purpose text box (a comment, a note, your own wording, an answer) ends with Enter,
  Shift-Enter makes a new line.

## NORMAL  (as shipped; nothing taken away)
All of vim as winmore has it: operators `d c y`, `p`, `x`, `r`, `J`, `.` not yet, `:s`, `i a I A o O`
into INSERT, `v V` (and `Ctrl-v`, which is the same as `v`) into VISUAL, `gr` asks a model to
address your notes and opens REVIEW with its answer.

## INSERT  (as shipped)
The panel at the bottom; `Ctrl-Enter` applies; Esc cancels.  Unchanged, so nothing shipped breaks.

## VISUAL  (as shipped, plus the marks)
`v V` / mouse, `o` swaps the ends, `y d x c p`, Esc, `gv`.  Marking a selection for me:
`a` add a note (into ANNOTATE: what you want, in your own words), `s` slop (a word on why is
optional).  There is no `K`: a note whose text is the single word `keep` is a keep mark (details
tbd: how it is shown, and whether `slop` typed alone does the same for `s`).  `n` stays an alias of `a`;
the shipped `K` keeps working until the author says it goes.
*Differs from vim:* `a` does not start a text object (`vap`, `vaw`), because `a` is "annotate".
The text objects vim has in visual mode are not supported; `ip` `iw` etc. still work after an
operator in NORMAL (`dip`, `ciw`).

## ANNOTATE
A small box in the bottom pane.  Enter saves and ends; Shift-Enter new line; Esc discards.
This replaces the shipped Ctrl-Enter of the note box (the author, 2026-12-11).
Reached from VISUAL (`a`, `s`), from REVIEW (`Space`, `c`), and from FORM (`a` on a question).
*Differs from vim INSERT:* Esc discards instead of keeping the text, because a note saved by
accident is worse than one you retype.  The one exception is FORM, where the answer is live:
see below.

## REVIEW  (the editor's mode: I propose, you decide)
Opened by a program (`winmore propose FILE`) or by `gr`.  The text is shown unchanged with each
change I propose underlined and tinted blue (the current one barred in the margin; accepted green,
dropped grey, awaiting my reply amber).  The bottom pane, half the window, in the text's font and size, shows the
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
- SCROLL level (the default, and where a form always opens and returns): `j k`, arrows, `n N`,
  `Ctrl-d Ctrl-u`, `gg G` scroll and move between questions; `]u [u` next / previous unanswered;
  digits `1-9` choose an option without entering the question.  `Tab`, `Shift-Tab`, `l` or `i`
  enters the current question (WIDGET level); `a` goes straight to its comment box;
  `Enter` SUBMITS the form (it names any required question still empty and waits for a
  second Enter); `:w` also submits; `:q` cancels (`q q` as shipped).  Enter submits only here,
  never from inside a question (the author's reading, 2026-12-11; I took "enter submits the form" as the SCROLL-level Enter).
- WIDGET level, inside one question: `Tab` / `Shift-Tab` / arrows / `j k` walk its options and
  then its text or comment box (the box is entered by arriving at it); `Space` ticks or chooses
  and stays; `Enter` chooses the highlighted option and LEAVES the whole question (radio,
  checkboxes and text box together); `Esc` leaves it too without submitting anything; both
  return to SCROLL level at once, so keyboard scrolling resumes immediately.  In a text box
  `Enter` leaves (Shift-Enter new line).  `Esc` in a text box: details tbd (keep the typed text
  unsent, as now, or discard it; either way nothing is submitted).
*Differs from ANNOTATE:* in a form the answer is saved as you type (a quarter of a second after
each change); whether Esc discards what was typed in that one box is details tbd.

## Where winmore differs from vi, in one list
1. Esc returns to the window's base mode, which is REVIEW or FORM in those windows, not always NORMAL.
2. REVIEW switches the text-changing keys off and gives `d c o Space Enter y n` their review meanings.
3. In VISUAL `a` annotates, so vim's visual text objects `a?` are not available.
4. A note's box discards on Esc (a form's text box: details tbd).
5. `Space` is the second action on an item (tick, comment), not "right one character"; page down
   is `f`, `Ctrl-f`, `PageDown`.
6. `q` is `:q`, and does not record a macro (macros do not exist).

## Notes and revisions (the author's question, 2026-12-11)
Notes already live outside the file, in the database (`~/.local/share/winmore/winmore.db`), and every
write keeps the old file in `history/`.  Two gaps, both proposed and not yet built: (1) a note does
not record WHICH version of the text it was written against, so a later edit moves the line numbers
under it; it gets a `base` (the history snapshot or hash of the text), so any note can be shown on
the text as it was; (2) the notes table is edited in place (status, soft delete) with no journal,
against the standing rule "databases keep the events that change them": an append-only journal
written by triggers, with the replay test.  Then `winmore diff A B` compares two revisions.
