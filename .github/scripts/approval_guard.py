#! /usr/bin/env python3
"""Dismiss pull request approvals that no longer cover the code, except after trusted pushes.

This replaces the branch rule "Dismiss stale pull request approvals when new commits are
pushed", which treats every pusher the same. Run by .github/workflows/approval-guard.yml:

* MODE=push (pull_request_target, synchronize): someone pushed to PR $PR_NUMBER and its
  head is now $HEAD_SHA. If the pusher ($PUSHER_ID, the event's sender, which GitHub
  authenticates) is not a trusted maintainer, every approval given on an earlier commit
  is dismissed. A trusted maintainer's push keeps them.

* MODE=review (workflow_run after "PR reviewed"): someone reviewed a PR from
  $HEAD_OWNER:$HEAD_BRANCH.

Both modes then dismiss any approval from a non-trusted user who has pushed to the PR,
so nobody outside the trusted list can approve commits they pushed themselves. Who pushed
is read from this workflow's own pull_request_target runs, whose titles name the PR and
whose actor is the pusher. A PR can't change those runs: pull_request_target always runs
the workflow file from the base branch.

Commit authors are never used: they are whatever the pusher's git config says.

Requires an authenticated `gh` (GH_TOKEN) with pull-requests: write and actions: read.
"""

from __future__ import annotations

import argparse
import json
import os
import subprocess
import sys
from collections.abc import Callable, Mapping

# GitHub user id -> login. Ids, because a login can be renamed and then re-registered by
# someone else. Changing this list needs a code owner's review (see CODEOWNERS).
TRUSTED = {
    52469396: "m-m-adams",
    138174805: "seangoodvibes",
    122173759: "stellar-aria",
}

WORKFLOW_FILE = "approval-guard.yml"
# Must match `run-name` in .github/workflows/approval-guard.yml.
PUSH_TITLE = "Push to #{number} by "

Run = Callable[[list[str]], str]


def run_gh(args: list[str]) -> str:
    return subprocess.run(
        ["gh", *args], check=True, capture_output=True, text=True
    ).stdout


def json_lines(output: str) -> list:
    return [json.loads(line) for line in output.splitlines() if line.strip()]


def get_pr(run: Run, repo: str, number: int) -> dict:
    return json.loads(run(["api", f"repos/{repo}/pulls/{number}"]))


def open_prs_from(run: Run, repo: str, owner: str, branch: str) -> list[dict]:
    return json_lines(
        run(
            [
                "api",
                "-X",
                "GET",
                "--paginate",
                f"repos/{repo}/pulls",
                "-f",
                "state=open",
                "-f",
                f"head={owner}:{branch}",
                "--jq",
                ".[] | @json",
            ]
        )
    )


def approvals(run: Run, repo: str, number: int) -> list[dict]:
    """Reviews that currently count as approvals (dismissed ones have state DISMISSED)."""
    reviews = json_lines(
        run(
            [
                "api",
                "--paginate",
                f"repos/{repo}/pulls/{number}/reviews",
                "--jq",
                ".[] | @json",
            ]
        )
    )
    return [r for r in reviews if r["state"] == "APPROVED" and r.get("user")]


def pushers(run: Run, repo: str, pr: dict) -> set[int]:
    """Ids of everyone who has pushed to the PR since it was opened."""
    title = PUSH_TITLE.format(number=pr["number"])
    runs = json_lines(
        run(
            [
                "api",
                "-X",
                "GET",
                "--paginate",
                f"repos/{repo}/actions/workflows/{WORKFLOW_FILE}/runs",
                "-f",
                "event=pull_request_target",
                "-f",
                f"created=>={pr['created_at']}",
                "-f",
                "per_page=100",
                "--jq",
                ".workflow_runs[] | {display_title, actor} | @json",
            ]
        )
    )
    return {
        r["actor"]["id"]
        for r in runs
        if r.get("actor") and (r.get("display_title") or "").startswith(title)
    }


def dismiss(run: Run, repo: str, number: int, review: dict, message: str, out) -> None:
    run(
        [
            "api",
            "-X",
            "PUT",
            f"repos/{repo}/pulls/{number}/reviews/{review['id']}/dismissals",
            "-f",
            f"message={message}",
            "-f",
            "event=DISMISS",
        ]
    )
    print(
        f"#{number}: dismissed approval {review['id']} by {review['user']['login']}",
        file=out,
    )


def check_pr(
    run: Run,
    repo: str,
    pr: dict,
    out,
    pusher: dict | None = None,
    head_sha: str | None = None,
) -> None:
    """Apply both rules to one PR. `pusher` and `head_sha` are set for a push event."""
    number = pr["number"]
    current = approvals(run, repo, number)
    dismissed: set[int] = set()

    if pusher is not None and pusher["id"] not in TRUSTED:
        for review in current:
            if review["commit_id"] != head_sha:
                dismiss(
                    run,
                    repo,
                    number,
                    review,
                    f"@{pusher['login']} pushed new commits after this approval. "
                    "Please review the changes again.",
                    out,
                )
                dismissed.add(review["id"])
    elif pusher is not None:
        print(
            f"#{number}: push by trusted maintainer {pusher['login']}, approvals kept",
            file=out,
        )

    untrusted_reviewers = [
        r
        for r in current
        if r["id"] not in dismissed and r["user"]["id"] not in TRUSTED
    ]
    if not untrusted_reviewers:
        return
    pushed = pushers(run, repo, pr)
    if pusher is not None:
        pushed.add(pusher["id"])
    for review in untrusted_reviewers:
        if review["user"]["id"] in pushed:
            dismiss(
                run,
                repo,
                number,
                review,
                f"@{review['user']['login']} has pushed commits to this PR, so their "
                "approval can't count. Someone else needs to approve it.",
                out,
            )


def main(
    argv: list[str] | None = None,
    run: Run = run_gh,
    environ: Mapping[str, str] = os.environ,
    out=sys.stdout,
) -> int:
    argparse.ArgumentParser(
        description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    ).parse_args(argv)

    repo = environ["GITHUB_REPOSITORY"]
    mode = environ["MODE"]
    # Errors fail the job on purpose: a run that silently did nothing would leave a
    # stale approval in place, and a red run shows up on the PR's Actions tab.
    if mode == "push":
        pr = get_pr(run, repo, int(environ["PR_NUMBER"]))
        pusher = {"id": int(environ["PUSHER_ID"]), "login": environ["PUSHER_LOGIN"]}
        check_pr(run, repo, pr, out, pusher=pusher, head_sha=environ["HEAD_SHA"])
    elif mode == "review":
        prs = open_prs_from(run, repo, environ["HEAD_OWNER"], environ["HEAD_BRANCH"])
        if not prs:
            print(
                "No open PR from {HEAD_OWNER}:{HEAD_BRANCH}, skipping".format(
                    **environ
                ),
                file=out,
            )
        for pr in prs:
            check_pr(run, repo, pr, out)
    else:
        raise SystemExit(f"Unknown MODE {mode!r}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
