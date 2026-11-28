---
name: write-programming-tutorials
description: Write or revise hands-on programming tutorials in the style of the official Dart tutorials. Use when a learner asks for a walkthrough, lesson, numbered tutorial, or clearer instructions about where code goes and how to test it.
---

# Write hands-on programming tutorials

Use [Diátaxis: Tutorials](https://diataxis.fr/tutorials/) for lesson design and Dart's [Build your first app](https://dart.dev/learn/tutorial/first-app) and [Fetch data from the internet](https://dart.dev/learn/tutorial/fetch-data) for presentation. Borrow Dart's verb-led tasks, visible results, and comments that explain consequential lines, not Dart-specific markup.

## Keep the lesson learning-oriented

[Diátaxis](https://diataxis.fr/) distinguishes four reader needs: a **tutorial** guides a learner through a practical experience; a **how-to** helps an already-capable reader solve a task; **reference** gives facts to look up; **explanation** develops understanding. Keep one reliable path through the tutorial. Link to troubleshooting recipes, API reference, or deeper rationale rather than turning the lesson into all four at once.

Show the end result up front. Start with a small success, repeat the core action with one meaningful variation, and tell the learner what to notice at each checkpoint. Give enough local explanation to make the action intelligible without breaking the flow: Diátaxis's advice to minimize explanation is not a reason to omit the purpose of a step.

## Before writing

1. Read the repository's `AGENTS.md`, tutorial roadmap, previous lesson, and relevant sources and project files. Check which files and functions really exist, what builds them, and what is only planned. Don't claim a fixture or API exists because an older lesson mentions it.
2. Pick one concrete outcome and the smallest fixture that proves it. State the prerequisites, exact starting directory, shell/toolchain, and whether the learner is working in a scratch folder or integrating into the repo. Keep optional design extensions after the first working checkpoint.
3. Honor the repository's learning contract. In this engine, write Markdown under `tutorials/`, not project implementation. Default to C99 examples, label Windows-specific instructions, and keep actual verification builds outside the checkout. Preserve numbered filenames and update cross-links if you rename a lesson.

## Write each lesson as actions the learner can take

- **Goal and prerequisites:** Say what observable result the reader will get and link the exact prior lesson or setup step they need.
- **Tasks:** Use short, verb-led titles and numbered instructions when the order matters. For each snippet, tell the learner to **create** or **open** an exact path (relative to a named directory). Say whether to replace the entire file, add a declaration before `#endif`, insert a helper above `main`, or change a specific existing line. Put the path immediately before the code block in ordinary Markdown. Avoid bare instructions like “sketch the data structure” or “implement a parser.”
- **Show existing code around an edit.** Follow Dart's [Define the `searchWikipedia` function](https://dart.dev/learn/tutorial/interactivity) example: put the file path immediately above the fence, and show recognizable anchors inside the snippet, such as `// ... existing CopyPlan tests ...`. Mark the addition or replacement and name the unchanged function, test, or declaration before and after it when those neighbors exist. For edits inside a function, show enough of that function to identify the insertion point. Tell the learner to keep the existing code; omission comments are context, not instructions to delete it. Use the comment syntax of the snippet's language. Full-file snippets do not need omission markers.
- **File roles and connections:** Explain why a header, source file, fixture, or generated file exists. Show at least one caller. For a generated artifact, show the command that produces it, where it lands, and who includes or loads it. If multiple files compile together, name them in the build command or say exactly which project consumes each file. A small file tree helps if paths cross directories.
- **Checkpoints:** Give a command run from a named directory, the expected output or exit status, and a common failure with a specific fix. After the happy path, ask the learner to change one thing and predict what happens. Make clear whether output was observed in verification or is only expected from the exercise.
- **Review and next lesson:** Summarize what the checkpoint proved and what it didn't. Separate scratch code from eventual integration and name the integration destination. Link the next lesson; add a short optional knowledge check only if it reinforces the concept.

## Build behavior one failing test at a time

- For a new function, start with one concrete fixture and, if necessary, a compiling stub. Show the exact test to run and the assertion that should fail. A linker error is not the intended first red result. Neither is undefined behavior: use a sentinel inside real backing storage, a stub, or a deliberately incomplete branch so a failing assertion is safe to reproduce.
- Make the smallest implementation that passes. If one specific model is enough, start there: use known slots or one direct operation before introducing loops, searches, or reusable abstractions. Label temporary assumptions so they cannot be mistaken for the final contract.
- Add one test that breaks the current assumption before generalizing it (for example, reorder fields before teaching name lookup). Explain why the current code fails and which new behavior forces the next change. After each green, rerun the earlier tests. Refactor only with the suite green.
- Give exact insertion or replacement points and the expected red and green results for each checkpoint. Do not front-load a full implementation and ask the learner to test it afterward.

## Format C and C++ examples for readability

- Always use braces for `if`, `else if`, and `else` bodies, even for a single statement. Use braces for loop bodies too. Put the body on its own indented line in fenced snippets.
- Always parenthesize the operand of `sizeof`: write `sizeof(Memory)` for a type, `sizeof(block)` for a variable, and `sizeof(items[0])` or `sizeof(*field)` for other expressions. Apply this to inline examples as well as fenced code blocks.
- Use designated initializers whenever setting named struct members, including nested fixtures and generated C tables. Keep `{0}` for whole-object zeroing and positional values for arrays without named members. Use C99 designators in C and set the Google Test project to C++20 for C-style test snippets; in C++, write the designators in declaration order.

- Name copy and migration roles `source` and `destination`, not `old` and `new`. In `CopyOp`, match the engine's `src_offset` and `dest_offset` field names. Use version numbers such as `V1` and `V2` when describing schema versions rather than copy direction.

## Teach the math before compressing it

- Prefer named intermediate values and separate checks over compact arithmetic idioms or compound conditions when teaching layout, offsets, and capacity. Names such as `remaining`, `padding`, and `markers_that_fit` should tell the learner what each result measures. For a one-item fixture, compare the available bytes to the item size; introduce division by the stride only when counting how many items fit.
- Walk through non-obvious formulas with concrete numbers and units. Show a boundary that fits exactly and one that doesn't, or use a small diagram. Explain preconditions in the same order as the code, especially when one check makes an unsigned subtraction, addition, or multiplication safe. Don't replace an understandable sequence with a clever equivalent just to save lines.
- **Use SVG for every tutorial diagram.** Save an `.svg` under `tutorials/diagrams/` and embed it inline with a relative Markdown image link and descriptive alt text. Replace ASCII art, box-drawing text, and Mermaid diagrams when revising a lesson; don't introduce them as alternatives. Keep byte counts and boundary examples in the surrounding prose so the explanation still works without the image. Command output, grammar, tables of exact values, and source fixtures are not diagrams and stay as text.
- **Every memory diagram must use a byte grid**: draw equal-sized cells, one cell per byte. Inside each cell, use a `0x`-prefixed hexadecimal address or block-relative byte offset, never a payload value. Say which addressing scheme the grid uses; for an offset, name its base. Put any payload values outside the cells and label them as values. When the surrounding arithmetic is decimal, show the matching hex offset at key boundaries (for example, `64 = 0x40`) and keep sizes in bytes. Point labeled arrows at the start boundary and span occupied cells with labeled braces or brackets that state the size and unit. Apply the same labeling to every comparable region. Distinguish padding, free space, and out-of-bounds bytes without relying on color alone. If you omit bytes, mark the gap and name the omitted range.
- Work out the arithmetic next to the grid. Label each operand and result by role and unit (for example, `64 (Engine offset) + 4 (Engine size in bytes) = 68 (Game offset)`). Use the same names as the code and keep the equation near the boundaries it explains. Separate element counts from byte counts.
- For diagrams of workflows or data relationships, don't add a byte grid unless the boxes really represent bytes. Name each arrow or link, label inputs and outputs, and use a concrete example from the lesson. Check text and arrow spacing at a readable embed width, provide SVG title and description, and verify that the SVG parses and the relative embed resolves.
- **Use a type scale, not one-off font sizes.** For a roughly 760 px-wide SVG, start with 20 px semibold/bold for the title, 16 px for key labels and worked arithmetic, and 14 px for secondary annotations and most byte labels. Reserve 12 px for dense tokens or tight cells at native size. These are starting points, not universal minimums: SVG text shrinks with the embed. At the actual reading width, split a crowded diagram, wrap labels, or show fewer bytes before shrinking essential text further. Use weight and spacing along with size to establish hierarchy.
- Use Inter with Segoe UI/system fallbacks for prose and headings, and JetBrains Mono with Cascadia Mono/Consolas fallbacks for offsets and code. Use dark ink on a light canvas with muted blue, mint, and amber for distinct roles; keep boundary labels readable without color. Don't depend on network fonts when rendering a local SVG.

## Explain decisions and comment the code

- **Explain why here and now.** Near each non-obvious step, state what problem it solves and what would go wrong without it. Tie the rationale to an observable checkpoint when possible. For example: “Build `memory` as a static library because it supplies functions, not an entry point. If you build it as an application, MSVC will look for `main`.” Distinguish a language requirement from a project decision or a simplification made for this fixture.
- **Comment the consequential lines.** In each substantial snippet, add terse, accurate comments where a learner might otherwise miss an invariant, ownership rule, ordering dependency, boundary check, or deliberate test value. Put the comment directly above the relevant line or block. For example, `/* Check the offset before subtracting so size_t cannot wrap. */` teaches more than `/* Check bounds. */`. Do not annotate every line or repeat the syntax. Keep comments valid for the snippet's language and compile mode.
- **Connect code and behavior.** After the snippet, point out what changed and what result proves it. To teach a design choice, prefer a safe variation with a predicted outcome over a long comparison of alternatives. Keep extended trade-offs in a short linked explanation or an optional section after the first passing checkpoint.

## Cite the sources the learner can verify

- Cite externally checkable claims about language rules, toolchain settings, APIs, ABI, and platform behavior close to the first relevant claim. Use descriptive Markdown links to the exact section of a primary source: a language standard or committee draft, official compiler or platform docs, or upstream library documentation. For example, link an assertion's control-flow behavior to the [GoogleTest assertions reference](https://google.github.io/googletest/reference/assertions.html), not a generic search result.
- For claims about this checkout, cite the relevant repository path or link to the actual declaration, project file, or fixture. Label proposed design choices as proposals; a source that documents the mechanism does not endorse the project's design. Attribute adapted snippets and check reuse terms when applicable.
- Verify that each cited page supports the specific claim and applies to the version or platform taught. Never invent a citation or claim you verified an inaccessible source. Add a short **Sources and further reading** section when it offers a useful route to deeper material; it does not replace links alongside key claims.

## Final pass

Read the lesson from a blank editor and fresh terminal: Can the learner name every file, put each snippet in its place, build and run it in order, and recognize success or failure? Resolve missing declarations, inputs, commands, and call sites, or label an incomplete snippet as an optional design sketch. If you verify runnable snippets, compile the text as written in a temporary directory and report what you actually ran. Do not fill in the project's implementation for the learner.

Before handing it off, check that prerequisites point backward in the roadmap, each non-obvious decision has a concise rationale, control-flow bodies have braces, `sizeof` operands have parentheses, substantial snippets explain their critical lines, and key technical claims have verified citations. Remove any explanation that neither helps with the current action nor prepares the learner to interpret its result.
