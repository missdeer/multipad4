---
name: resolve-github-issue
description: Resolve GitHub issues end to end with two subagents, each independently implementing, building, smoke-testing, committing, pushing, creating PRs, addressing reviews, CI failures and conflicts, and merging when ready. Use for requests to resolve a specific GitHub issue or work through all open issues; not for issue lookup alone or standalone code reviews.
---

# GitHub Issue Resolution Workflow

The primary agent manages the queue, assigns work, and coordinates merges. Delegate implementation and delivery to two subagents whenever possible. The same subagent independently owns each issue until its PR is merged and the issue is closed.

Skip independent review channels by default. Do not start cross-checks or multi-agent reviews, but address actual GitHub review comments and CI failures. Checks explicitly requested by the user for the current run take precedence.

## Scope and Authorization

- Before implementation, assess whether the issue is valid and reasonable based on the reported behavior, relevant code, and project scope. If the requested change is not justified or more information is needed, explain the evidence and next step instead of implementing it blindly.
- After processing each issue, use `gh issue comment` to reply to its creator, mentioning their GitHub handle. Summarize the outcome and rationale, link any PR, and report validation results or remaining blockers. Post this reply even when no code change is made.
- When specific issues are requested, resolve only those issues. When asked to clear the queue, keep claiming open issues in the current repository until a paginated recheck finds none. Pull requests do not count as issues.
- A request to execute this workflow authorizes code changes, commits, pushes, PR creation, necessary discussion replies, merges, and cleanup of remote branches, local worktrees, and local branches after merging, within the specified repository and task scope. Do not repeatedly ask for confirmation at each step. Requests only to inspect or plan do not authorize these actions.
- Do not interpret clearing the queue as closing unresolved issues, or merge unrelated bot PRs along the way.
- When requirements are ambiguous, first read the issue body, comments, attachments, and linked tasks. Continue unaffected work. If a user decision is necessary, ask only about the blocking point.
- If authentication, permissions, external services, or missing required information block progress, report the specific blocker and unfinished work. Do not bypass branch protection, required checks, or approvals, or retry the same failure indefinitely.

## Claiming Work and Isolation

1. Read the repository's `AGENTS.md`, project scope, and build conventions. Check remotes, the default branch, workspace status, and existing worktrees. Protect the user's uncommitted and untracked files.
2. Always use `gh` to access GitHub resources, including issues, PRs, comments, reviews, and CI. Use `gh api` for direct API calls; do not use GitHub plugins, browsers, or other HTTP clients. Identify the repository from its remote; do not hard-code a repository, branch, or issue number from a previous run.
3. List open issues and PRs with pagination. Check for existing branches, PRs, or assignees already working on them to avoid duplicate implementation. Identify dependencies and prioritize tasks that can be completed independently.
4. Start two subagents, each claiming a different issue. Use a separate branch and worktree for each issue, with build directories and temporary files inside that worktree. Do not share a CMake cache or write code concurrently in the primary workspace.
5. If only one issue exists, one subagent implements it independently while the other only monitors the queue and PR. If no tasks remain, do not invent work, add cross-reviews, or duplicate changes for the same issue.
6. The primary agent keeps a brief status record: issue, owner, worktree, branch, PR, blockers, and next step. Assign the next available issue immediately after a task finishes. Sequence work when shared files or dependencies would conflict.

Each assignment must specify the issue URL, isolated workspace location, repository rules, acceptance criteria, authorization to commit, push, and merge, the instruction to skip independent reviews and cross-checks, and who will perform the merge. Require the subagent to complete the entire cycle below autonomously, without waiting for the primary agent at every step.

## Subagent Delivery Cycle

1. **Implement.** Read the issue and relevant code, search callers, and identify affected interfaces, resources, and tests. Reuse existing implementations, fix the root cause, and preserve data protection and error handling. Follow the project's performance priorities; do not add unrelated features or dependencies.
2. **Verify.** Complete a basic build and smoke tests. Add the smallest effective regression test for nontrivial changes. Provide screenshots for visual changes as required by the repository. Keep screenshots captured for testing in an ignored temporary directory; do not stage or commit them to the Git repository. Commit immediately after tests pass; do not wait for unavailable independent review channels. Record manual checks that were not performed.
3. **Commit and push.** Follow repository conventions and the commit skill when available. Stage your own changes by filename and retain hooks and signing. Push the dedicated branch; never force-push the default branch. Prefer ordinary pushes when updating the PR branch. If rewriting is necessary, use force-with-lease only on your own branch.
4. **Create a PR.** Use one focused PR per issue. Describe the problem and final behavior, include `Closes #<issue-number>`, and report validation results and remaining manual checks. Update an existing PR instead of creating a duplicate. Use structured arguments or `gh --body-file` for multiline bodies, preserving actual newlines.
5. **Monitor the current commit.** Track the PR's latest head, CI, review threads, and merge status. Success on an older head is not evidence that a new commit passes. Poll about every 60 seconds and back off on rate limits or temporary network failures; avoid busy-waiting.
6. **Address reviews.** Read actual review comments, fix confirmed issues within scope, add relevant regression tests, rerun affected checks, and push to the same PR. Reply with how each comment was addressed, and resolve threads only after fixing the issue. Explain with evidence when a comment does not apply; do not ignore valid concerns to get a merge. Fix the root cause of related edge cases together instead of adding character-by-character special cases.
7. **Address CI failures.** Read failed job logs and fix the cause. Rerun only clearly transient failures; do not repeatedly rerun to hide consistent failures. You may cancel older runs for the same PR that have been superseded by a new commit and still consume resources. Keep the latest run; do not cancel runs for other PRs or the default branch.
8. **Resolve conflicts.** Sync with the default branch and resolve conflicts in your own worktree, preserving valid behavior from both sides. Rerun affected builds and smoke tests before pushing. The primary agent only coordinates dependencies and merge order; it does not need to recheck the implementation.
9. **Merge.** Merge immediately using a method allowed by the repository once all expected CI for the current head succeeds, required checks are satisfied, valid review concerns are addressed, and no conflicts remain. Jobs not expected to run because their trigger conditions do not apply may remain skipped. Assign exactly one person or agent to perform the merge to avoid duplicate actions by the primary agent and subagent. Do not wait for additional reviews that were not requested.
10. **Finish.** Confirm that the PR is actually merged and the issue is closed. Delete the corresponding remote branch, local worktree, and local branch as described below, and report the merge commit, validation, and cleanup results. If automatic closure did not occur, verify that the task is complete before closing the issue. Refresh the queue before claiming another task.

## Cleanup After Merging (Required for Every PR)

- When claiming a task, record the dedicated worktree's absolute path, remote, and branch name. Clean up only this task's resources. Do not delete the default branch, the user's workspace, or other agents' branches or worktrees.
- Confirm that the PR is merged and record its final head SHA. Verify that the local and remote branches to be deleted still point to that SHA. If new commits have appeared, preserve the affected resources and report them; do not delete subsequent work.
- Run cleanup from the primary workspace or another directory that will be retained. Confirm that the implementation agent has stopped using the worktree and that it contains no uncommitted changes or untracked files that must be preserved. Before deleting generated files, verify that their absolute paths are inside the task's worktree. Do not use wildcards or force-remove worktrees.
- Delete the PR's remote head branch, for example with `git push <remote> --delete <branch>`. If the platform already deleted it automatically, consider this step complete. Do not rely on `gh pr merge --delete-branch` to clean up a separate local worktree automatically.
- Remove the worktree with `git worktree remove <absolute-path>`, then delete the local branch with `git branch -d <branch>`. Squash or rebase merges may fail the ancestry check. Use `git branch -D <branch>` only after verifying that the PR is merged, the local branch exactly matches the final PR head, and no additional work exists.
- Finally, verify that the remote branch, local branch, and worktree no longer exist. If permissions, open files, or unsaved work prevent cleanup, preserve the state and report the specific remaining resources. Do not mark cleanup complete.

## Build Conventions for the Current Repository

Follow the latest `AGENTS.md`. MultiPad4 is a Windows C++/Win32 project. Each worktree uses its own `cmake-msvc-build/` directory. If the cmake-build or commit skills are available, read and follow them first. Do not bypass the build wrappers by invoking cmake or ninja directly.

```powershell
bash -lc "cmake-reconfigure cmake-msvc-build"
bash -lc "cmake-build cmake-msvc-build"
ctest --test-dir cmake-msvc-build --output-on-failure
```

Run configuration for the first build and reconfigure after changing `CMakeLists.txt`. CTest includes file I/O tests and editor integration smoke tests. Check whether the current CI enables these tests; a successful build alone does not mean smoke tests passed. Read the current CI configuration instead of assuming a fixed matrix size or toolchain version.

## Queue Completion Criteria

- All requested tasks are merged and closed. In queue-clearing mode, perform another paginated check to confirm that no open issues remain.
- Finally, check your own PRs for outstanding CI failures, reviews, or conflicts. Explicitly list genuine blockers; do not claim that the queue is clear when it is not.
- Remote branches, local worktrees, and local branches for all merged tasks are cleaned up. Explain any resources that were retained.
- Safely fast-forward the local main branch to the remote default branch. If user changes or divergent history exist, preserve the state; do not force-reset. Do not delay already verified delivery with a redundant build after syncing unless a new risk appears.
- The final report lists resolved issues, PRs, merge commits, and build, test, and CI results. End with skipped checks and actual limitations. Newly appearing unrelated bot PRs do not expand the scope of this run.
