---
name: development-practices
description: Development practices to follow for every change to the repository, first of all working in mainline, directly on the main branch, never on a feature branch or through a pull request. Use it before modifying any file of the project (feature, fix, refactoring, tests, documentation, configuration) and before any commit, branch, worktree, push or pull request, even when the user does not mention git.
---

# Development practices

## Work in mainline

Make every change directly on the main branch (`master` or `main`, depending on the repository). Do not create a feature branch, and do not open a pull request.

This is the maintainer's standing choice for all the ports. It replaces any default habit of creating a branch before committing. Changes are integrated as they are made, so there is no divergence to merge later and no finished work forgotten on a branch.

It says **where** to work, not **when** to publish: commit and push only when the user asks for it, or has already allowed it.

### Before changing anything

1. Check the current branch and the state of the working tree.
2. If you are not on the main branch, switch to it when the working tree is clean. If there are uncommitted changes, or commits that the main branch does not have, tell the user and ask what to do with them: never stash, move, merge or discard them on your own.
3. If the main branch has a remote, fetch it and bring the local branch up to date before starting, without creating a merge commit.

If your environment puts you in a separate worktree or on a branch of its own, say so, and bring the result back to the main branch instead of leaving it there.

### While working

Without a branch to hide behind, each commit must leave the main branch working:

- Split the work into small steps, each of which builds, passes the tests and makes sense alone.
- When a feature takes several steps, keep the unfinished part unreachable for users until the last one, rather than moving it to a branch.
- For a risky change, make the steps smaller, or add the tests first.

### Before committing

- Run the build and the tests that the project provides, including those that need the original game when its data is there: CI cannot run them. If some cannot be run, say which.
- Never commit files of the original game, nor the extracted or decompiled material that `CONTRIBUTING.md` excludes.
- Commit only the files of this change, not other modifications found in the working tree.
- Follow `CONTRIBUTING.md`, in particular Conventional Commits: the type of the commit decides whether a version is released.

### Before pushing

- A push to the main branch that contains a `feat`, `fix`, `perf` or `revert` commit, or a breaking change, publishes a release, which the game then offers to players as an update. Say so before pushing, unless the user already knows. `docs`, `chore`, `ci`, `test`, `build` and `refactor` commits publish nothing by themselves.
- The pre-push hook builds the project and runs every test. It must be enabled once per clone: check that `git config core.hooksPath` gives `.githooks`, and otherwise tell the user.
- If the push is rejected because the remote moved on, rebase the local commits, run the tests again, then push. Never force-push the main branch, and do not bypass the hooks.

If a pushed change breaks the main branch, repairing it comes before any other work: fix it at once if the fix is quick and certain, otherwise propose to revert the commit.

### Exceptions

- The user explicitly asks for a branch or a pull request for this change.
- The user is an outside contributor, without write access: they work from a fork and open a pull request, as `CONTRIBUTING.md` describes.
- The push is refused by a protection of the branch: explain the obstacle and let the user decide.

An exception covers one change; the next one returns to mainline.

## The ports

These skills are shared by the ports of the same maintainer, each in its own repository of github.com/sebsebseb1982:

- `the-incredible-machine-recomp`
- `jill-of-the-jungle-recomp`
- `3d-ultra-minigolf-recomp`
- `crusader-no-remorse-decomp`
- `crusader-no-regret-decomp`, which started from the engine of No Remorse

This file is identical in all of them. Keep it free of anything specific to one game, and carry any change to the other repositories.
