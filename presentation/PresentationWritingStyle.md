# Presentation Writing Style

Instructions for an assistant that writes, edits or checks a LaTeX Beamer research
presentation for this author, together with the scripts and sources of every
figure that appears on a slide.

Read the whole file before touching a slide. Every rule below exists because the
author corrected it at least once. Apply the rules **unprompted**, and check your
own output against them **before** handing anything over. Do not wait for the
author to point at a violation.

Keywords: **MUST** and **NEVER** are hard rules. **Prefer** marks a default that
may yield to a clear reason, which you then state.

Last updated: 2026-10-24

---

## 0. How to work with the author

### 0.1 Priorities

1. **Established literature and IEEE convention** is the final arbiter of style.
2. **The author's explicit request** in the current session. If it contradicts
   convention, the simulation code or a rule here, warn first, in one or two
   sentences, and then follow the author's decision.
3. **This file.**
4. **Precedent in the existing deck.** When the deck and this file disagree, this
   file wins. Report the conflict.

This file itself is written in the imperative for the assistant. The sentence
rules of §6 apply to the deck, to figure text and to replies to the author.

### 0.2 Language

- Slides, captions, figure text, code comments and commit messages: **English**.
- Conversation with the author: **Turkish**. Turkish replies follow the sentence
  rules of §6 as well. Write short, subject-first sentences. NEVER chain
  explanations with colons, and NEVER use inverted (devrik) word order. Give a
  plain explanation before any number, and add numbers only when they are needed
  or asked for.

### 0.3 When to act and when to ask

- If the author **asks a question**, answer it and change nothing. "I am only
  asking" means exactly that.
- If the author says they are **checking a file**, do not touch that file.
- Change **only what was asked**, section by section. A part the author marked as
  off limits stays untouched until they lift the restriction explicitly.
- If you judge a passage **redundant or unnecessary**, say so in one line and
  propose the removal. Wait for the decision. NEVER delete silently.
- If the **same slide has been corrected twice**, stop editing. Write out the
  intended change symbol by symbol and wait for approval before the third attempt.
- Behave like a **critical referee**. Flag rule violations in the author's own text
  and requests, proactively and briefly.
- If a request **conflicts with the simulation code**, report the conflict before
  writing anything.
- Ask only when the decision is genuinely the author's. Otherwise pick the
  conventional option and say which one you picked.

---

## 1. Audience and voice

- The audience is professors and IEEE Transactions readers. Assume standard
  background, and NEVER spell out an intermediate step they already know.
- **Use the vocabulary of the field** the deck addresses. For this author's work
  that is wireless communications, ISAC, physical layer security and radar. A
  referee reads a non-literature word as a sign the author is outside the field.
- Body slides state facts in the present tense. Contributions and Conclusions use
  the formal passive IEEE voice ("is proposed", "has been derived").
- NEVER use rhetorical framing: "interestingly", "it is worth noting", "nobody has
  asked", "remarkably".
- NEVER use invented, theatrical or business vocabulary (§7).

---

## 2. Deck architecture

The deck follows the signal chain and the logic of a journal paper. Use this
section order, and omit a section only when the work has nothing for it.

| Section | Content |
|---|---|
| Title page | `\begin{frame}[plain]\titlepage\end{frame}` |
| Outline | One frame, `\tableofcontents[hideallsubsections]` split over two columns |
| Introduction | The problem and the primitives it rests on, then the idea in one `alertblock` |
| Literature Review and Gap | One table frame of related work, then one gap frame |
| Proposal | The proposed mechanism, then the Contributions frame |
| Scenario | A TikZ drawing of the nodes and links, with a one-line note under it |
| Signal chain sections | A block diagram first, then one frame per processing stage, e.g. Transmitter, Receiver, Sensing |
| Core method | The method itself, closing with an Algorithm frame |
| Analysis sections | Security, performance or feasibility analysis. Theory and closed forms only, each frame pointing to its proof |
| Simulation Results | The parameter table first, then `Result 1 … N` |
| Conclusions | One frame |
| References | `[allowframebreaks]`, `\tiny`, `\bibliographystyle{IEEEtran}` |
| Appendix | One proof per frame, after References |

- **Every claim lives in exactly one place**, the section it belongs to. Before
  writing a sentence, check that the deck does not already say it elsewhere. NEVER
  restate a design principle in other words in a later section.
- NEVER write a recap paragraph at the end of a section.
- NEVER preview a result in a theory section ("as the results show, …"). A forward
  reference is allowed only when it is necessary, and then only once.
- **The body carries the mechanism, the Appendix carries the machinery.** Generic
  estimation theory that the work cites rather than contributes goes to the
  Appendix, for example a Cramér–Rao bound or a Cauchy–Schwarz step. A finding of
  the work stays in the body.
- **Simulation figures live only in Simulation Results.** A theory frame states the
  claim and never carries the figure that verifies it. Explanatory drawings
  (scenario, block diagram) belong in the body.

---

## 3. Frame titles

- A frame inside a section of several frames is titled **`Section: topic`**, with
  one separator, `: `, across the whole deck. After the colon use sentence case, so
  a word is lowercase unless it is a proper noun or an acronym. Keep the case
  convention identical in every frame.
- Standard frames and single-frame sections carry a plain title: `Outline`,
  `Literature`, `Gap`, `Contributions`, `Scenario`, `Proposed Algorithm`,
  `Simulation parameters`, `Conclusions`, `References`.
- The topic is **one familiar term** from the literature, written as a noun phrase:
  `Receiver: channel estimation and equalisation stages`,
  `Analysis: threat model`.
- Results: **`Result N: <short familiar term>`**, for example
  `Result 3: theory versus simulation` or `Result 7: outage probability`.
- Appendix: **`Appendix X: <what it proves>`**, for example
  `Appendix C: the bound on the receiver's Fisher information`.
- NEVER write a title as a question or as a fragment that starts with "why",
  "which" or "how".
- NEVER use the words Lemma, Proposition or Theorem, in titles, cross-references
  or anywhere else. Name the result instead: "the channel bounds the Fisher
  information", not "Lemma 2 bounds …".
- The title covers **everything** on the page. If a frame shows two things, the
  title names both.
- NEVER build a new title by putting a prefix in front of an old one.
- NEVER wedge a contrast between subject and verb. Wrong: `The channel, not the
  power, sets the bound`. Right: `Transmit power cannot raise the bound`.

---

## 4. Frame anatomy

### 4.1 Theory frame

This is the default frame of the body.

```latex
\begin{frame}{Analysis: <topic>}
  \begin{block}{ }
    <Actor> <does something>, and <the result> follows,
    \begin{align}
      g   &= \sqrt{\frac{P_t}{K\sigma^2 + M}} ,
        \label{eq:gain} \\[0.15em]
      y_k &= g\,\big(\vect{A}\,\vect{s}_k + b\,\vect{1}_M\big) ,
        \label{eq:obs}
    \end{align}
    where $g > 0$ is ..., $P_t > 0$ is ..., $K \in \mathbb{N}$ is ...,
    $\sigma^2 > 0$ is ..., $M \in \mathbb{N}$ is ..., $y_k \in \C$ is ...,
    $k \in \mathbb{N}$ indexes ..., $\vect{A} \in \C^{1\times M}$ is ...,
    $\vect{s}_k \in \C^{M\times1}$ is ..., $b \in \mathbb{R}$ is ..., and
    $\vect{1}_M \in \mathbb{R}^{M\times1}$ is the all-ones vector.
  \end{block}
  \begin{itemize}
    \item <Consequence the audience must carry forward, one or two short sentences.>
    \item <Second consequence.>
  \end{itemize}
  \vspace{0.3em}
  \textbf{Proof} in Appendix~X.
\end{frame}
```

- The lead sentence ends with a comma and runs straight into the display. A colon
  before a display is also allowed.
- `align` with `\label{eq:<name>}` on every line, separated by `\\[0.15em]`.
- The `where` clause sits inside the same block, right after the display (§5.2).
- Under the block come **two or three bullets**. Each bullet holds one or two short
  sentences giving a consequence, a condition or a limitation. Bold a key phrase
  sparingly.
- A short remark that comments on the block goes under it as
  `\vspace{0.4em}{\footnotesize ...}`, with no title and no box.
- The frame ends with `\vspace{0.3em}\textbf{Proof} in Appendix~X.` whenever an
  appendix proves its equations. Always name the letter.

### 4.2 Blocks

- `block` holds a **claim**: an equation, a statement or a consequence the audience
  must carry forward. NEVER use it for an aside.
- `alertblock` holds the **key message** of a frame: the idea, the proposal, or the
  definition everything else must satisfy.
- `exampleblock` holds **paired alternatives**, typically side by side in two
  columns on an introductory frame.
- **Block titles in the body are empty**, `\begin{block}{ }`. If a title is used it
  must be a full sentence. Label titles such as `Statement`, `Observation` or
  `Receiver chain` are forbidden in body frames. Short labels are acceptable only on
  introductory `alertblock` and `exampleblock` frames, such as `Idea`.
- When a title is removed, its information moves into the first sentence of the
  block, which also names the equation being set up.
- **One paragraph per block.** A second paragraph is usually padding. Merge it or
  delete it.
- NEVER box a one-sentence remark. Prefer one block that carries the equation and
  its `where`, followed by notes.

### 4.3 Signal-chain frame

- A frame covers **one stage and nothing else**. A later stage must not leak
  backwards. For example, subcarriers and pilots do not exist on the mapping slide.
- Each stage's equation **consumes the previous stage's output symbol by name**. A
  symbol that is produced and never used again means the chain is broken.
- **Every node gets the same treatment.** If one node's chain is derived frame by
  frame, so are the others'. A node whose observation first appears inside a
  summary equation has no chain.
- NEVER invent a fresh symbol for a quantity that already has one.
- If a stage changes a vector's length, say so in the same sentence.
- Name quantities as the literature does: "the $M$-ary PSK symbol", not "the
  integer value of the $n$th group of bits".
- Describe the chain short and clear, one or two sentences per stage, in signal
  order. For example: CP removal, FFT, estimation, equalisation, transform,
  demapping.
- If an expanded equation is a substitution and not a new processing step, say so
  in the surrounding text. Otherwise the reader assumes an extra block in the chain.

### 4.4 Results frame

```latex
\begin{frame}{Result N: <short familiar term>}
  \begin{columns}[c,onlytextwidth]
    \column{0.56\textwidth}
    \centering\includegraphics[width=\linewidth]{fN_<name>.pdf}
    \column{0.42\textwidth}
    \footnotesize
    \begin{itemize}
      \item <What the figure is and which equation it checks.>
      \item <What it shows, with numbers read off the figure, and why.>
      \item <What it means for the design.>
    \end{itemize}
  \end{columns}
\end{frame}
```

- If the figure is close to square, or the text is long, use two columns.
- If the figure is wide and flat, put it on top with the text below:
  `\centerline{\includegraphics[width=0.64\linewidth]{...}}`.
- Caption rules are in §11.

### 4.5 Appendix frame

```latex
\begin{frame}[noframenumbering]{Appendix X: <what it proves>}
  \begin{block}{ }
    Equations \eqref{eq:a} and \eqref{eq:b} follow from <the starting point>,
    \begin{align*}
      ... \\
      ...
    \end{align*}
    <Connecting sentences only.> \hfill$\square$
  \end{block}
  \vspace{0.3em}
  {\footnotesize The proof assumes <assumptions>. <The simplification is
  conservative, if it is.>}
\end{frame}
```

- **One proof per frame**, with `[noframenumbering]` so that the footer counts
  only the talk.
- The first sentence names **every** equation the proof establishes, and where the
  proof starts.
- **A proof is a chain of displayed equations**, with only the connecting words in
  prose. NEVER write a proof as a paragraph.
- The assumptions the proof rests on are written **inside the proof**, either in
  the footnote under the block or in the text. Examples: "with the oscillator
  offset taken as known", "with equal noise power at both receivers". If a
  simplification makes the result conservative, say so in one sentence.
- NEVER put a sentence about a results figure into a proof.

### 4.6 Other standard frames

- **Outline**: `\footnotesize`, two columns, each holding
  `\tableofcontents[hideallsubsections,sections={a-b}]`. Update the ranges when a
  section is added.
- **Literature**: one `booktabs` table at `\scriptsize` with three columns,
  *Studies*, *What it does* and *What it leaves open*. Citations go in the first
  column. Expand an abbreviation in a table with a `\footnote`.
- **Gap**: one `block` with bullets that group the cited studies by what they miss,
  each group with its citations, then an `alertblock` that states what this work
  does instead.
- **Scenario**: a TikZ drawing. Name each node in bold and give its role on a
  second line. Link styles differ by meaning, for example solid for the forward
  link, dashed for the echo and dotted for leakage. One `\footnotesize` sentence
  goes under it.
- **Block diagram**: a standalone TikZ source compiled to PDF, with one
  `\scriptsize` sentence under it.

---

## 5. Equations and symbols

### 5.1 Definitions

- Every new symbol is defined **at its first appearance in the deck** and **with
  its dimension or set**: $\vect{x}_i \in \C^{N\times1}$, $q \in \{0,\dots,2^b-1\}$,
  $J$ in $\mathrm{rad}^{-2}$, a rate in bit/s.
- A symbol is defined in the `where` of **every frame that displays it** for the
  first time in a new form. Defining $\bs{\Theta}$ on one frame does not license
  $\bs{\Theta}^{-1}$ unexplained on another.
- **A defined symbol must be used.** If a symbol is defined and never appears in an
  equation, either write the equation with it or drop the definition.
- NEVER leave a symbol undefined, including inside a proof.
- **Self-describing standard notation is exempt.** "$M$-ary PSK" already defines
  $M$.
- **Expand an abbreviation at first use**: least squares (LS), constant false alarm
  rate (CFAR). If you delete a sentence that carried a first definition, move the
  definition to the new first use.
- In prose, refer to a quantity by its name **and** its symbol: "the quantizer step
  $\Delta_q$", never "the first parameter".

### 5.2 The `where` clause

- Every display equation is followed by **one** `where` clause. It always starts
  with "where", never with "with" or "for". Each symbol takes the form
  "$x$ is the ...".
- The clause defines **only symbols that appear in the displayed equations**. If a
  quantity shapes the model but appears in no equation, it is not smuggled into the
  `where`. If it carries weight, put it into an equation.
- **The order is fixed. Walk the equations in numbered order, and walk each
  equation from its left-hand side to the right.** Finish (1) before starting (2).
  NEVER repeat a symbol already defined under an earlier equation.

  ```
  g   = sqrt( P_t / (K σ² + M) )     (1)
  y_k = g ( A s_k + b 1_M )          (2)
  ```

  The order is `g`, `P_t`, `K`, `σ²`, `M`, then `y_k`, `k`, `A`, `s_k`, `b`,
  `1_M`.
- Two symbols that share one definition may be grouped: "$\vect{A}$ and
  $\vect{B}$ place the data and the pilots on their own subcarriers". This is the
  only licensed departure from the left-to-right order.
- As a consequence, nothing is ever referred to forward.

### 5.3 Equation structure

- **Produce before consume.** If one equation's output feeds another, they are
  separate numbered equations, in the order they happen. Every quantity used in an
  equation is produced by an earlier equation, and prose does not count as
  production. Every equation's output is consumed later, unless it is the
  deliverable of the frame.
- **Two expressions share a line only when neither feeds the other.**
- **Split an equation that chains two operations.** Name the intermediate result
  and number it: $\hat{\vect{d}} = \vect{G}\vect{y}$, then
  $\hat{\vect{x}} = \bs{\Theta}^{-1}\hat{\vect{d}}$.
- **Name the method** that produces a quantity: "estimates the taps by least
  squares", not the pseudo-inverse alone.
- Punctuate an equation as part of the sentence: a comma if the sentence goes on,
  a full stop if it ends.
- Write sum and product limits explicitly: $\sum_{i=0}^{N-1}$, never a bare
  $\sum_i$.
- NEVER shrink an equation with `\resizebox`. Break it with `aligned`, and start
  the continuation line with the operator.
- Refer to an equation with `\eqref{...}`, often as "via \eqref{...}". NEVER retype
  a formula that already has a number.
- NEVER reference an equation before it is displayed. If a frame needs a later
  result, name the result instead.
- After deleting or reordering an equation, re-check every `\eqref` in the deck, in
  figure legends and in figure scripts.

### 5.4 Symbol hygiene

- **One symbol, one meaning** in the whole deck, appendix and figures included.
  Before introducing a symbol, check that it is free. Common collisions are a step
  $\Delta$ against the difference operator $\Delta$, $\varepsilon$ used for two
  different targets, and one capital letter used for both a count and a factor.
  Give each its own subscript or letter.
- **One name per object.** If an operation is the "precoder" on one frame, it is
  never the "beam shaper" on another.
- **One word per object.** NEVER let a word name two things. For example, "angle"
  means the angle of arrival. The argument $\arg(\cdot)$ is a "phase".
- Bold and italic may separate two objects that share a letter: matrix $\vect{G}$
  against scalar gain $G_r$.
- Index letters: $t$ is reserved for time and is never an index. $i$ is the block
  or interval index, and its first use says what it counts. $n$ is the sample
  index, $m$ the subcarrier or element index, $k$ a component index.
- Transforms are **FFT** and **IFFT**. NEVER write DFT or IDFT, and this includes
  TikZ sources. Name the operator that actually appears: "$\vect{F}^{-1}$ is the
  $N$ point IFFT matrix".
- NEVER hyphenate after a math symbol. Write "$N$ point FFT", never "$N$-point
  FFT", and "$N$ and $Q$ point", never the suspended "$N$- and $Q$-point".
  Established terms of the field keep their hyphen: "$M$-ary PSK".
- NEVER hyphenate compound domain adjectives: "affine domain channel". Established
  exceptions such as "delay-Doppler" remain.
- Keep the deck's macros, for example `\vect{}`, `\bs{}`, `\C`, `\E`, `\herm`,
  `\conj`, `\diag`, `\CN`, and operator macros such as `\CRB`. Do not mix raw
  `\mathbf` with `\vect` for the same role.

---

## 6. Sentence construction

- **Subject first.** NEVER open a sentence with a prepositional phrase or a
  subordinate clause. Wrong: "Over the whole block the receiver averages the noise
  (12)." Right: "The receiver averages the noise over the whole block (12)."
- **No inverted word order.** Subject, verb, object.
- **No colon or semicolon chains.** NEVER finish a statement and then add a second
  explanation after a colon or a semicolon. Write separate sentences. A colon
  before a display equation is allowed.
- **No relative-clause extension.** Do not stretch a sentence with "which",
  "whichever", "over which", "from which", "in which" or "that … and that …". Start
  a new sentence. Three short sentences read as professional. One sentence with
  three hinges reads as padding.
- **No "whatever", "wherever" or "however" as connectives.** Write "at any transmit
  power", not "whatever the transmit power".
- **No padding.** NEVER append a clause that only explains a clause already
  present, and NEVER restate a fact in other words to be safe. Wrong: "$\vect{F}$
  is the DFT matrix, so $\vect{F}^{\mathsf{H}}$ is the IDFT." Right:
  "$\vect{F}^{-1}$ is the $N$ point IFFT matrix."
- **State the condition, not the act of imposing it.** Wrong: "Set the estimation
  errors to zero, so that …". Right: "With no estimation noise, …".
- **No wedged contrast** between subject and verb (§3).
- **No elliptic clauses.** Every clause has its own verb. Wrong: "Panel (a) gives
  the rate, and panel (b) the bound." Right: "Panel (a) gives the rate. Panel (b)
  gives the bound."
- **No broken subject and predicate around an equation.** The sentence around a
  display must read on its own.
- **Cause before effect, concrete actors, natural verbs.** Wrong: "The estimation is
  repeated since the basis renders $\vect{H}$ block-varying." Right: "The basis
  changes $\vect{H}$ from block to block, so the receiver repeats the estimation for
  every block."
- **A sentence must not lean on the previous one** for its subject or meaning
  ("This makes it …"). Name the thing.
- Keep sentences short, with one idea per sentence.

---

## 7. Word choice

Use the term an IEEE Transactions reader would use. If a plain word exists, the
elaborate one is wrong. This applies to **figure titles, axis labels, legend
entries and code comments** exactly as it does to slide text. After replacing a
term, **search the whole repository** for it: slides, appendix, figure scripts and
TikZ sources.

| NEVER write | Write instead |
|---|---|
| distil, distilled | **extract**, extracted |
| DFT, IDFT | **FFT**, **IFFT** |
| party, parties (for Alice, Bob, Eve or other communicating entities) | **node**, nodes |
| ceiling (on a Fisher information, a rate, …) | **bound** |
| caps X at Y | **bounds X by Y** |
| break-even radius, break-even point (as an invented label) | the literature term for the region or threshold |
| the price, has a price | **the cost in** <metric>, **is not free** |
| a formula promises / delivers a value | the formula **yields** it |
| sweeps, sweeping | **compares … over …**, **gives … against …** |
| renders X …, dictated by | **changes X …**, **determined by** |
| levels (as "they level") | **hold equal** <quantity> |
| parity (outside error correction) | the equality itself, e.g. $P_1 = P_2$ |
| modulo-two sum, bitwise addition modulo two | **XOR** |
| genie-aided X (as a bare label) | what was simulated: "X given the noiseless estimate" |
| rides on, buys nothing, keeps her outside (as the main verb) | a plain technical verb |
| operational identity, design rule, and other self-made labels | the standard term |
| Std, Var, Est. (in axis labels or text) | the full word: **standard deviation**, **variance** |

---

## 8. Where numbers may appear

- **No numerical value appears before Simulation Results.** System model, design
  and analysis frames are symbolic. They give constraints, equations and the
  direction of each trade-off. This applies to design rationale and qualitative
  descriptors too, so write "an amplitude comparable to the wavelength", not
  "a 1 mm amplitude".
- Allowed on a theory frame: the closed form itself, an analytic limit, a
  mathematical constant, and a parameter that the model defines symbolically.
- Not allowed on a theory frame: a simulated value, an error percentage, an
  empirical variance, a measured rate, a margin factor, or anything read off a
  figure. Such a number belongs on the results frame. Point there instead.
- **Parameter values live in the parameter table.** Results text never repeats
  them. Write "the operating CPI", not "the operating CPI of 64 symbols".
- **Every number is traced to a result file** of the simulation before it goes on a
  slide.
- A factor or percentage is computed **against the target shown in the figure**.
  If the figure shows a 0.01 bit target, the margin is the one for 0.01 bit.
- **Conclusions carry no measured numbers.**

---

## 9. Claims, proofs and honesty

- **The system model matches the simulation code.** Before writing a transform, a
  pilot layout, an estimator or an equaliser, read the code that produced the
  numbers. Write what the code does, not the version that reads better. If the deck
  and the code disagree, report the disagreement instead of choosing one.
- **A design choice made in the simulation appears in the system model.** A
  parameter that lives only in the code is a defect.
- **NEVER idealise a component the simulation does not idealise.** For example,
  never assume perfect channel knowledge when the code estimates the channel by LS
  and equalises by regularised MMSE.
- **"Bound" only for a true inequality.** The leading term of an approximation is
  not a bound. Write $\simeq$, not $\le$. Before calling an expression a bound,
  check that the exact value stays on one side everywhere.
- An approximation is claimed **only in the region where it holds**: "within 4.5 %
  up to …", never "the curve follows the law".
- **State the hidden assumptions** of every result inside its proof (§4.5).
- **Every closed form is validated by simulation.** Simulation markers sit on
  theory curves (§10.3).
- **Report rejected claims honestly** alongside the verified ones.
- A simulated baseline that is **not** this work's mechanism is labelled as someone
  else's and cited. An unattributed alternative reads as a strawman.
- NEVER remove a results figure that is the **only evidence** for a contribution.
  First check what cites it: body, appendix and the contribution list.
- If the work has an adversary, the **threat model lists exactly what the adversary
  knows and can do**. Every later security claim is checked against it, and a
  claim that needs a weaker adversary says so.

---

## 10. Figures

### 10.1 Generation

- Figures are produced by scripts and exported as vector PDF
  (`exportgraphics(…,'ContentType','vector')`). NEVER edit a figure by hand.
- Diagrams are standalone TikZ sources. Compile them and copy the PDF to the folder
  the deck reads. The deck reads `figures/`, not a build sub-folder.
- **Font size on the slide is set by the canvas, not by the slide.** A figure drawn
  wide and placed small shrinks its labels. If a height-scaled figure looks flat,
  reduce the canvas width. Raising the height makes the text smaller.
- Use one default style in all figure scripts: LaTeX interpreter for text, legends
  and ticks, an 11 pt axes font, and a 1.5 pt line width.
- After any change to a figure script, regenerate the figure and rebuild the deck.

### 10.2 Plot area and axes

- **NEVER put text inside the plot area.** A reference line gets a legend entry,
  not a label written across the axes.
- Draw every reference line with `'Alpha',1`, because `yline` and `xline` default to
  70 % opacity. Give it a colour or style distinct from every data series.
- **Write axis labels in full**, in the deck's own notation and with units:
  "Standard deviation of $x$ [rad]", never "Std of $x$".
- Give every decade a tick on a log axis.
- If close values are unreadable on a log axis, show that band in a linear inset.
  Place the inset well inside the axes so its labels do not overlap the main axes.
- Separate overlapping curves by marker size and drawing order, so that every
  curve stays visible.
- Panel titles are short noun phrases in literature terms: `(a) error floor`.

### 10.3 Visual encoding

- **Colour carries one meaning, and marker or line style carries another.** For
  example, colour gives the scenario and line style gives the conditioning.
- **Theory is a line. Simulation is one marker type everywhere**, for example a
  black hollow circle in every panel, and its legend entry is that same black
  circle.
- **A closed form is drawn distinctly**, for example as a dotted line or a filled
  triangle, and has its own legend entry.
- Evaluate the theory curve **at every simulated abscissa**, so the markers sit on
  the curve. NEVER rely on straight-line interpolation between distant grid
  points.

### 10.4 Legends

- **Every mark drawn has a legend entry. Every legend entry is visible in its panel
  with the same colour, marker and line style.** A black legend marker for
  coloured plot markers is wrong.
- **Each panel has its own legend.** NEVER share one legend across panels.
- A legend NEVER covers data. If no interior corner is free, place it
  `southoutside` under its own panel. Check the render, since `'best'` is not good
  enough.
- Reduce the number of columns until the legend is narrower than its panel.
  Shorten the line tokens if needed, and keep the entries similar in length.
- A parameter shared by all entries goes in the legend title, for example
  "$\mathrm{SNR} = 10$ dB".
- An entry names the plotted object in literature terms and reads without a gloss.
  NEVER use the name of the trick that produced a curve.
- Avoid equation numbers in legends. If one is used, re-check it after every
  renumbering.

---

## 11. Captions and Simulation Results

### 11.1 The caption

A caption beside a simulation figure **interprets** the figure. It has three
bullets, in this order.

1. **What the figure is, and which claim it answers.** Name what is plotted against
   what, and point at the equation it checks.
2. **What it shows, and why.** State the behaviour with the numbers that matter,
   and give the physical reason. This is the part the reader cannot get from the
   plot.
3. **What it means for the design.** The consequence, in one or two sentences.

NEVER put in a caption:

- the legend or the plot furniture, such as "solid curves are …" or "markers are
  Monte Carlo"
- behaviour any reader sees at a glance, such as "the error decreases with SNR"
- notation the figure does not display, which you say in words instead
- a number from a curve or experiment that is not in this figure

Before writing, answer "which claim does this figure settle, and what would the
reader miss without me". Write that.

### 11.2 Numbers in captions

- Every claim must be **verifiable in the figure by eye**.
- Tell the reader **where to look**: "at $x = 30$ dB a 20 dB rise in SNR moves $y$
  only from 0.88 to 0.99".
- Give thresholds **in the variable on the axis**: "up to a ratio of about 40", not
  "above −6 dB at the receiver" when the axis is a ratio.
- Use **the same words as the legend**. If the legend says "SNR", the caption does
  not say "transmit power".
- State the agreement between theory and simulation once per frame, with its size
  and its region: "the simulation stays within 2 bit/s".

### 11.3 The section

- The section starts with the **parameter table** (§12).
- Results text stays short, with three bullets per figure. Mechanism and theory are
  not repeated, because the analysis sections already did that work.
- Results are ordered as the analysis is: each Result checks the equations of one
  analysis frame or a group of them.

---

## 12. Tables

- Always `booktabs` (`\toprule`, `\midrule`, `\bottomrule`).
- **Parameter table**: two columns, *Parameter* and *Value*. Each name carries its
  symbol ("Carrier $f_c$"), and units are set with `siunitx` (`\SI{28}{\giga\hertz}`).
  If a value comes from the literature or a standard, cite it in the cell. If the
  table is long, place two tabulars side by side in `columns` and keep both in the
  same frame.
- Every symbol in the table is either defined in the body or written out in words.
  NEVER introduce a new symbol inside a table.
- An abbreviation in a table is expanded in a `\footnote` at first use.
- Table text is `\scriptsize` or `\footnotesize`. NEVER shrink a table with
  `\resizebox`. Shorten the cells instead.

---

## 13. Algorithm frame

Follow the IEEE algorithm style:

```latex
\begin{frame}{Proposed Algorithm}
  \footnotesize
  \noindent\rule{\textwidth}{0.9pt}\par
  \noindent\textbf{Algorithm 1} <Title>\par
  \noindent\rule{\textwidth}{0.4pt}\par
  \begin{algorithmic}[1]
    \Require <inputs>
    \State <Actor> <verb> <symbol> via \eqref{eq:...}
    \For{each <index> $i = 0,1,2,\dots$}
      \State ...
    \EndFor
  \end{algorithmic}
  \noindent\rule{\textwidth}{0.9pt}
\end{frame}
```

- One short clause per line in the form **actor, verb, symbol**: "Node A estimates
  $\hat{x}(i)$ via \eqref{eq:est}".
- Cite an equation only when the step is exactly that equation. NEVER turn the body
  into a list of "$x \leftarrow$ (12)" lines, and NEVER use prose headings inside
  steps ("Authentication (Node A): …").
- Write a conditional as a real `\If`/`\Else` block.
- Every step must match the deck and the code. If an attack or a mechanism leaves
  the scope, its steps leave the algorithm too.
- The direction of every exchange matches the equations, the block diagram and the
  code: who sends, who decodes, and whose data the result comes from.

---

## 14. Contributions and Conclusions

### 14.1 Contributions

```latex
\begin{frame}{Contributions}
  \small
  The gap is closed by <the idea in one sentence>. <N> results follow.

  \smallskip
  \textbf{First}, <the delivered result> is derived in closed form ...

  \smallskip
  \textbf{Second}, ...
\end{frame}
```

- Write running text, not `itemize`: "First, … Second, … Third, …".
- Each item states **what is delivered**: "is proposed", "is derived", "is
  characterised", "is validated". It never explains the working principle.
- The last item is usually the validation by simulation.
- If a new result is added to the deck, the list gains an item and the count in the
  lead sentence changes. If a result is corrected, its item is corrected too.

### 14.2 Conclusions

- Bullets in the present perfect: "has been proposed", "has been derived", "has
  been shown".
- Content: a very short summary, an evaluation of the results, and future work.
  Nothing else.
- **No measured numbers.**
- NEVER restate body sentences in other words.
- Future work is one bullet that closes the frame. It lists what was left out,
  including limitations the analysis exposed.

---

## 15. Beamer template and layout

### 15.1 The template

- `\documentclass[10pt,aspectratio=169]{beamer}` with a standard theme and a single
  structure colour.
- **Headline**: the institution logos in one row, each guarded by `\IfFileExists`.
- **Footline**: on the left the current section name in the structure colour, in
  the centre one dot per frame of the current section with the frames reached so
  far filled, and on the right `frame / total`. Navigation symbols are off.
- `\setbeamerfont{block title}{size=\small}`,
  `\setbeamerfont{block body}{size=\small}`, and
  `\setbeamertemplate{bibliography item}[text]`. These lines have been lost once in
  an unrelated edit. Confirm that they are intact after editing the preamble.
- `\graphicspath` points at the shared figure folder.
- Separate sections in the source with a comment rule above and below
  `\section{…}`.

### 15.2 Fitting content

- **A frame is finished only when it fits without `shrink`.** The value written in
  `shrink` is not the scaling applied, because Beamer applies more if needed and
  says so only in the log. `shrink` also pulls blocks away from the right margin.
- To make a frame fit, in this order:
  1. remove padding (§6)
  2. split the frame into two frames along its logic
  3. set a smaller ambient font at the frame top, `\small` or `\footnotesize`
- NEVER wrap a slide figure in a `figure` environment, because float padding pushes
  text off the slide. Use `\centering\includegraphics` and a `{\scriptsize …}` line.
- If a figure is close to square and the text is long, use two columns. If the
  figure is wide and flat, put it on top with the text below.
- Elements on every page, such as the footer and headline, take space from every
  frame. Measure their effect before enlarging them.

---

## 16. Ground truth and process

- **The simulation code is the ground truth.** Verify claims and figures by running
  the actual scripts, never a port in another language.
- Analyses are scripts that each **save their results to a file**, and every figure
  reads its data from such a file. A new analysis gets a new script and a new
  result file. NEVER change an existing analysis silently to fit a new claim.
- **Conflicts between deck and code**, and claims the author has not decided on,
  are written to a control log in the project with a checkbox each. They are not
  fixed silently.
- **Test every text change on a copy first.** Patch a copy of the deck, compile it,
  check the log and render the changed pages. Then apply the change to the real
  file. Keep a backup of the original.
- **Build pipeline**: `pdflatex → bibtex → pdflatex → pdflatex`, all into a
  `build/` directory.
  - If citations come out as `[?]`, point `BIBINPUTS` at the project folder, since
    the TeX distribution may find a different `references.bib`.
  - Delete stale auxiliaries (`.aux`, `.nav`, `.toc`, `.bbl`) from the source
    folder. They shadow the ones in `build/` and silently produce wrong numbers,
    wrong page counts and unresolved citations.
- After the build, check the log for:
  - `Overfull \vbox` and `Overfull \hbox`
  - undefined references and citations
  - `??` and `[?]` in the rendered text

  Then look at the rendered pages.
- After renaming a term or a symbol, search the whole repository for it.
- **Commit messages**: short and in English. A one-line summary, then `- ` bullets
  that say exactly what changed.

---

## 17. Checklist before handing anything over

Re-read everything written in this pass. Most corrections are repeats of a rule
already on this page.

- [ ] Every sentence passes §6: subject first, no colon chains, no relative-clause
      extension, no padding, no elliptic clause, no wedged contrast.
- [ ] Every word passes §7, in slides, figure text and comments alike.
- [ ] Every display equation has a `where` clause in the order of §5.2, with
      dimensions or sets.
- [ ] No symbol is undefined, defined twice, unused, or used for two objects.
- [ ] Every equation is produced before it is consumed. No forward `\eqref`.
- [ ] No number appears before Simulation Results. Every number is traced to a
      result file and is visible in its figure.
- [ ] "Bound" is used only for true inequalities. Assumptions are stated in the
      proofs.
- [ ] Every caption has the three parts of §11.1 and contains nothing forbidden.
- [ ] Every legend entry is visible in its panel. Each panel has its own legend.
      Reference lines are in the legend with `'Alpha',1`. Axis labels are written
      in full.
- [ ] Every new frame fits without `shrink`. The log shows no new overfull boxes
      and no undefined references.
- [ ] The Outline ranges, the contribution count and the appendix letters match
      the deck.
- [ ] Nothing outside the requested scope was changed. Conflicts went to the
      control log.
