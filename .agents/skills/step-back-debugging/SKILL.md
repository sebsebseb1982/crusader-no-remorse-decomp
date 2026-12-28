---
name: step-back-debugging
description: Forces a step back before any bug fix, by checking how widespread the symptom really is, whether the faulty element is the one the report names, and where else the same cause can strike. Use it whenever something has to be debugged or fixed, such as a bug report, a crash, a failing test, a regression, a wrong output or display, or "X doesn't work", even when the fix looks obvious or the user already names the culprit.
---

# Step back before fixing

A bug report says where someone noticed a problem. It does not say how far the problem extends, or what causes it. A fix aimed at the reported spot often hides one instance and leaves the cause in place.

## The rule

Do not write the fix until you have answered the three questions below with evidence and written the checkpoint. Reading code, reproducing the bug, adding temporary logs and writing a failing test are all allowed before that, since they produce the evidence.

This applies to obvious bugs too: an obvious fix is the one nobody questions. Scale the effort, not the rule. For a typo, one search and a three-line checkpoint are enough.

If the user needs an emergency workaround first, provide it, call it a workaround, then come back to the questions.

## Start from the facts

Separate what was observed from what was concluded. "The save button is broken" is a conclusion; "after clicking Save, the file is unchanged" is an observation. Treat a cause suggested by the user as a hypothesis to test first, not as a fact.

Reproduce the bug if you can. If you cannot, say so, and treat what follows as less certain.

## Question 1: Is the symptom wider than reported?

The report gives one case. Look for the boundary between what fails and what works by changing one thing at a time:

- other inputs, values or sizes, including first, last, empty and maximum;
- other elements of the same kind (screens, commands, records, endpoints);
- another order of actions, a fresh state, a second run;
- another platform, configuration or version, if relevant.

Find at least one nearby case that works. The difference between it and the failing case is often the best clue to the cause.

## Question 2: Is the culprit really the element described?

Trace the wrong result back to the first point where something becomes wrong. The place where it shows is often only the last link. Consider at least one serious explanation outside the named element:

- the caller, or the data it passes;
- a shared function, a conversion, a cache, some global state;
- timing, or the order of operations;
- the configuration, a dependency, the build, a stale file;
- the expectation itself: a wrong test, a misread specification, or a behavior of the original game. The ports aim to be faithful, so check what the original does before calling an oddity a bug, and say what supports it.

Then find an observation that separates the explanations, and make it. The cause you keep must explain every failing case **and** why the working cases work. If it leaves one unexplained, it is wrong or incomplete: keep looking.

## Question 3: Where else can the same cause strike?

Once the cause is known, search for it, not for the symptom:

- the other users of the faulty function, value or assumption;
- copies and variants of the same code;
- mirror operations (read/write, open/close, add/remove, encode/decode);
- parallel implementations for other platforms or formats;
- the sister ports, listed at the end: they share code or solutions, such as the self-update, the PortMaster package, the build and the workflows, and the two *Crusader* games share an engine.

Check each candidate. Code that looks similar may be correct, because its inputs are different. If a sister port is not available on the machine, write "not checked". If it is affected, report it and propose the fix there; do not change another repository without being asked.

## Checkpoint

Show this to the user before the fix. Keep it short, and write "not checked" rather than guess.

```
Observed:   <the facts, and how they were reproduced>
Extent:     <what fails, what works, where the boundary is>
Cause:      <the first point where things go wrong, and the evidence>
Ruled out:  <other explanations, and what excluded them>
Elsewhere:  <places checked: affected / not affected / not checked>
Fix:        <what will change, and why at that level>
```

"The bug is local and the report was right" is a perfectly good conclusion, once checked. Do not invent a wider problem to justify the exercise.

The checkpoint is not a request for permission. Carry on with the fix, unless the findings change what the user asked for.

## Fix at the right level

- Fix the cause where it arises. Be wary of a fix that only adds a special case, a null check, a retry or a delay where the symptom shows.
- Fix the other places affected by the same cause when the change is small and of the same nature.
- Report, rather than fix, the unrelated bugs you came across and anything that needs a redesign or changes other behavior. Stepping back widens the investigation, not the change.

## Verify as widely as you investigated

Check the reported case, at least one other affected case if there is one, and a case that already worked. Where the project has tests, add one that targets the cause, and confirm that it fails without the fix.

If a check contradicts the cause, or a first fix does not work, go back to question 2 instead of stacking a second fix on top.

In your final message, give the cause, the real extent compared with the report, what was fixed, and what remains unfixed or unchecked.

## Example

Report: "The last image of the intro animation is never shown."

- **Tempting fix:** hold the last image longer.
- **Extent:** logging every image drawn shows that 7 of 31 are skipped. The last one is just the one people notice.
- **Cause:** the animation code is correct. The conversion from the source timer to game ticks rounds some durations down to zero.
- **Elsewhere:** two other animations use this conversion. One loses images too; the other has only long durations and is not affected.
- **Fix:** correct the conversion, with a test that no duration becomes zero. The tempting fix would have left 6 images missing here, and the second animation broken.

## The ports

These skills are shared by the ports of the same maintainer, each in its own repository of github.com/sebsebseb1982:

- `the-incredible-machine-recomp`
- `jill-of-the-jungle-recomp`
- `3d-ultra-minigolf-recomp`
- `crusader-no-remorse-decomp`
- `crusader-no-regret-decomp`, which started from the engine of No Remorse

This file is identical in all of them. Keep it free of anything specific to one game, and carry any change to the other repositories.
