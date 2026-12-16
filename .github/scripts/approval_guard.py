#! /usr/bin/env python3
"""Check that every approval on a pull request still covers its latest commit.

This replaces the branch rule "Dismiss stale pull request approvals when new commits are
pushed", which treats every pusher the same. Pushes by the maintainers in TRUSTED keep
approvals; pushes by anyone else don't. Run by .github/workflows/approval-guard.yml.

An approval counts only if all of these hold:

* Its reviewer is trusted, or has never pushed to the PR (nobody else can approve their
  own commits).
* Nobody outside TRUSTED has changed the PR's base branch since it was given.
* The guard has a record of who put the PR's head commit there (a push, or opening the
  PR). PRs opened before the guard existed have none until their next push.
* It was given on the PR's head commit, or the head can be traced back to the approved
  commit through recorded pushes that were all made by trusted maintainers. A push with
  no record breaks the chain, so a push that never triggered the guard (a push made with
  another workflow's token, a push while the PR was closed, a run that never started)
  makes approvals stop counting instead of letting them through.

Pushes and base changes are recorded by the guard's own pull_request_target runs: each
run's title names the PR and the commits before and after the push, and its actor is the
user GitHub authenticated for the push. Those runs always use this workflow as it is on
the base branch, so a PR can't fake them. Deleting a run only breaks a chain, which
makes approvals stop counting. Commit authors are never used: they are whatever the
pusher's git config says.

Approvals that don't count are dismissed. The script then sets the "Approval guard"
commit status on the PR's head: success only if nothing that doesn't count is left.
In the merge queue it fails if it found anything at all, because the queue already
accepted the PR on those approvals.

Modes (MODE):
  event        pull_request_target: PR_NUMBER, plus EVENT_ACTION, ACTOR_ID, ACTOR_LOGIN,
               BEFORE, AFTER, HEAD_SHA and BASE_CHANGED describing the event that started it
  review       workflow_run after "PR reviewed": HEAD_OWNER, HEAD_BRANCH
  merge_group  MERGE_GROUP_HEAD_REF, the queue's branch for one PR
  dispatch     PR_NUMBER, to re-check a PR by hand

Requires an authenticated `gh` (GH_TOKEN) with pull-requests: write, statuses: write
and actions: read.
"""

from __future__ import annotations

import argparse
import json
import os
import re
import subprocess
import sys
from collections.abc import Callable, Mapping, Sequence
from dataclasses import dataclass

# GitHub user id -> login. Ids, because a login can be renamed and then re-registered by
# someone else. Changing this list needs a code owner's review (see CODEOWNERS).
TRUSTED = {
    52469396: "m-m-adams",
    138174805: "seangoodvibes",
    122173759: "stellar-aria",
}

WORKFLOW_FILE = "approval-guard.yml"
STATUS_CONTEXT = "Approval guard"
# The listing API returns at most this many runs for a filtered query.
MAX_RUNS = 1000
MAX_CHAIN = 500

# Must match `run-name` in .github/workflows/approval-guard.yml.
PUSH_TITLE = re.compile(r"^Push to #(\d+) by \S+: ([0-9a-f]{40})\.\.([0-9a-f]{40})$")
BASE_TITLE = re.compile(r"^Base of #(\d+) changed by \S+$")
OPEN_TITLE = re.compile(r"^Open #(\d+) at ([0-9a-f]{40}) by \S+$")
QUEUE_REF = re.compile(r"/pr-(\d+)-[0-9a-f]+$")

Run = Callable[[list[str]], str]


@dataclass(frozen=True)
class Record:
    kind: str  # "push", "base" or "open"
    actor_id: int
    login: str
    created_at: str
    before: str = ""
    after: str = ""


class GuardError(Exception):
    pass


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


def records(run: Run, repo: str, pr: dict) -> list[Record]:
    """Pushes and base changes recorded for the PR since it was opened.

    Only runs on the PR's base branch count. pull_request_target runs the workflow from
    the base branch, so a run on any other branch used that branch's copy of the file,
    which anyone who can push a branch could have written.
    """
    number, base = str(pr["number"]), pr["base"]["ref"]
    found: list[Record] = []
    page = 1
    while True:
        data = json.loads(
            run(
                [
                    "api",
                    "-X",
                    "GET",
                    f"repos/{repo}/actions/workflows/{WORKFLOW_FILE}/runs",
                    "-f",
                    "event=pull_request_target",
                    "-f",
                    f"branch={base}",
                    "-f",
                    f"created=>={pr['created_at']}",
                    "-f",
                    "per_page=100",
                    "-f",
                    f"page={page}",
                ]
            )
        )
        if data["total_count"] > MAX_RUNS:
            # Some records would be out of reach; refuse rather than guess.
            raise GuardError(
                f"more than {MAX_RUNS} guard runs since #{number} was opened, "
                "so its push history can't be read"
            )
        runs = data["workflow_runs"]
        for r in runs:
            title, actor = r.get("display_title") or "", r.get("actor")
            if not actor or r.get("head_branch") != base:
                continue
            if (m := PUSH_TITLE.match(title)) and m[1] == number:
                found.append(
                    Record(
                        "push", actor["id"], actor["login"], r["created_at"], m[2], m[3]
                    )
                )
            elif (m := OPEN_TITLE.match(title)) and m[1] == number:
                found.append(
                    Record(
                        "open", actor["id"], actor["login"], r["created_at"], after=m[2]
                    )
                )
            elif (m := BASE_TITLE.match(title)) and m[1] == number:
                found.append(
                    Record("base", actor["id"], actor["login"], r["created_at"])
                )
        if len(runs) < 100:
            return found
        page += 1


def problem(review: dict, head: str, recs: Sequence[Record]) -> str | None:
    """Why the approval doesn't count, or None if it does."""
    reviewer = review["user"]
    if reviewer["id"] not in TRUSTED and any(
        r.kind != "base" and r.actor_id == reviewer["id"] for r in recs
    ):
        return (
            f"@{reviewer['login']} has pushed to this PR, so their approval can't count"
        )

    for r in recs:
        if (
            r.kind == "base"
            and r.actor_id not in TRUSTED
            and r.created_at > review["submitted_at"]
        ):
            return f"@{r.login} changed the base branch after this approval"

    if not any(r.after == head and r.kind in ("push", "open") for r in recs):
        # Even an approval of the head needs to know who put the head there, or
        # someone could push, delete the guard's run and approve their own commit.
        return f"there's no record of who pushed {head[:7]}"

    approved = review["commit_id"]
    current, seen = head, set()
    while current != approved:
        if current in seen or len(seen) >= MAX_CHAIN:
            return "the push history since this approval can't be followed"
        seen.add(current)
        pushes = [r for r in recs if r.kind == "push" and r.after == current]
        if not pushes:
            return (
                f"there's no record of who pushed {current[:7]}, "
                "so it can't be traced back to the approved commit"
            )
        for r in pushes:
            if r.actor_id not in TRUSTED:
                return f"@{r.login} pushed {current[:7]} after this approval"
        current = pushes[0].before
    return None


def dismiss(run: Run, repo: str, number: int, review: dict, reason: str) -> None:
    run(
        [
            "api",
            "-X",
            "PUT",
            f"repos/{repo}/pulls/{number}/reviews/{review['id']}/dismissals",
            "-f",
            f"message=Approval guard: {reason}. Please review the latest changes.",
            "-f",
            "event=DISMISS",
        ]
    )


def set_status(run: Run, repo: str, sha: str, ok: bool, description: str) -> None:
    run(
        [
            "api",
            "-X",
            "POST",
            f"repos/{repo}/statuses/{sha}",
            "-f",
            f"state={'success' if ok else 'failure'}",
            "-f",
            f"context={STATUS_CONTEXT}",
            "-f",
            f"description={description[:140]}",
        ]
    )


def check_pr(
    run: Run, repo: str, pr: dict, out, extra: Sequence[Record] = ()
) -> tuple[int, int]:
    """Dismiss approvals that don't count. Returns how many it found and how many failed."""
    number, head = pr["number"], pr["head"]["sha"]
    recs = records(run, repo, pr)
    # The run that is executing may not be listed yet.
    recs += [r for r in extra if r not in recs]
    found = failed = 0
    for review in approvals(run, repo, number):
        reason = problem(review, head, recs)
        if reason is None:
            continue
        found += 1
        login = review["user"]["login"]
        try:
            dismiss(run, repo, number, review, reason)
            print(f"#{number}: dismissed approval by {login}: {reason}", file=out)
        except subprocess.CalledProcessError as error:
            failed += 1
            print(
                f"::error::#{number}: couldn't dismiss approval by {login} ({reason}): "
                f"{error.stderr or error}",
                file=out,
            )
    if not found:
        print(f"#{number}: all approvals cover {head[:7]}", file=out)
    return found, failed


def guard_and_report(
    run: Run, repo: str, pr: dict, out, extra: Sequence[Record] = ()
) -> int:
    head = pr["head"]["sha"]
    try:
        found, failed = check_pr(run, repo, pr, out, extra)
    except (GuardError, subprocess.CalledProcessError) as error:
        detail = getattr(error, "stderr", None) or str(error)
        print(f"::error::#{pr['number']}: {detail}", file=out)
        set_status(run, repo, head, False, f"Couldn't check approvals: {error}")
        return 1
    if failed:
        set_status(
            run, repo, head, False, f"{failed} stale approval(s) couldn't be dismissed"
        )
        return 1
    note = f", dismissed {found}" if found else ""
    set_status(run, repo, head, True, f"Approvals cover {head[:7]}{note}")
    return 0


def event_records(environ: Mapping[str, str]) -> list[Record]:
    """The record the running pull_request_target run stands for."""
    actor_id, login = int(environ["ACTOR_ID"]), environ["ACTOR_LOGIN"]
    now = "9999-12-31T23:59:59Z"  # later than any review submitted so far
    action = environ.get("EVENT_ACTION")
    if action == "synchronize":
        return [
            Record("push", actor_id, login, now, environ["BEFORE"], environ["AFTER"])
        ]
    if action == "opened":
        return [Record("open", actor_id, login, now, after=environ["HEAD_SHA"])]
    if action == "edited" and environ.get("BASE_CHANGED") == "true":
        return [Record("base", actor_id, login, now)]
    return []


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

    if mode in ("event", "dispatch"):
        pr = get_pr(run, repo, int(environ["PR_NUMBER"]))
        if pr["state"] != "open":
            print(f"#{pr['number']} is closed, skipping", file=out)
            return 0
        extra = event_records(environ) if mode == "event" else []
        return guard_and_report(run, repo, pr, out, extra)

    if mode == "review":
        prs = open_prs_from(run, repo, environ["HEAD_OWNER"], environ["HEAD_BRANCH"])
        if not prs:
            print(
                "No open PR from {HEAD_OWNER}:{HEAD_BRANCH}, skipping".format(
                    **environ
                ),
                file=out,
            )
        return max([guard_and_report(run, repo, pr, out) for pr in prs], default=0)

    if mode == "merge_group":
        m = QUEUE_REF.search(environ["MERGE_GROUP_HEAD_REF"])
        if not m:
            print("::error::can't find the PR number in the merge queue ref", file=out)
            return 1
        pr = get_pr(run, repo, int(m[1]))
        found, _ = check_pr(run, repo, pr, out)
        if found:
            print(
                f"::error::#{pr['number']} was queued with {found} approval(s) that "
                "don't cover its latest commit",
                file=out,
            )
            return 1
        return 0

    raise SystemExit(f"Unknown MODE {mode!r}")


if __name__ == "__main__":
    sys.exit(main())
