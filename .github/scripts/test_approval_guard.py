#! /usr/bin/env python3
"""Unit tests for approval_guard.py and its workflow.

Run directly with:
    python3 .github/scripts/test_approval_guard.py
"""

import io
import json
import re
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import approval_guard as ag

GITHUB_DIR = Path(__file__).resolve().parents[1]
REPO = "owner/repo"
MARK, SEAN = 52469396, 138174805
ALICE, BOB, CAROL = 1001, 1002, 1003
LOGINS = {
    MARK: "m-m-adams",
    SEAN: "seangoodvibes",
    ALICE: "alice",
    BOB: "bob",
    CAROL: "carol",
}


def user(uid):
    return {"id": uid, "login": LOGINS[uid]}


def review(rid, uid, commit, state="APPROVED"):
    return {"id": rid, "user": user(uid), "commit_id": commit, "state": state}


class FakeGitHub:
    """Answers the gh calls approval_guard makes and records dismissals."""

    def __init__(self, reviews, push_runs=(), prs=None):
        self.reviews = list(reviews)
        # (pr number, pusher id) for each recorded pull_request_target run.
        self.push_runs = list(push_runs)
        self.prs = (
            [{"number": 7, "created_at": "2026-12-01T00:00:00Z"}]
            if prs is None
            else prs
        )
        self.dismissed = []
        self.calls = []

    def __call__(self, args):
        self.calls.append(args)
        path = next(a for a in args if a.startswith("repos/"))
        if m := re.fullmatch(
            rf"repos/{REPO}/pulls/(\d+)/reviews/(\d+)/dismissals", path
        ):
            assert args[args.index("-X") + 1] == "PUT"
            assert "event=DISMISS" in args
            self.dismissed.append(int(m[2]))
            return "{}"
        if re.fullmatch(rf"repos/{REPO}/pulls/\d+/reviews", path):
            return "\n".join(json.dumps(r) for r in self.reviews)
        if m := re.fullmatch(rf"repos/{REPO}/pulls/(\d+)", path):
            return json.dumps(next(p for p in self.prs if p["number"] == int(m[1])))
        if path == f"repos/{REPO}/pulls":
            assert "state=open" in args
            return "\n".join(json.dumps(p) for p in self.prs)
        if path == f"repos/{REPO}/actions/workflows/{ag.WORKFLOW_FILE}/runs":
            assert "event=pull_request_target" in args
            runs = [
                {"display_title": f"Push to #{n} by {LOGINS[uid]}", "actor": user(uid)}
                for n, uid in self.push_runs
            ]
            runs.append(
                {
                    "display_title": "Check approvals after a review",
                    "actor": user(CAROL),
                }
            )
            return "\n".join(json.dumps(r) for r in runs)
        raise AssertionError(f"unexpected call {args}")


def push(gh, pusher, head="new"):
    out = io.StringIO()
    env = {
        "GITHUB_REPOSITORY": REPO,
        "MODE": "push",
        "PR_NUMBER": "7",
        "HEAD_SHA": head,
        "PUSHER_ID": str(pusher),
        "PUSHER_LOGIN": LOGINS[pusher],
    }
    gh.push_runs.append((7, pusher))
    assert ag.main([], run=gh, environ=env, out=out) == 0
    return out.getvalue()


def reviewed(gh):
    out = io.StringIO()
    env = {
        "GITHUB_REPOSITORY": REPO,
        "MODE": "review",
        "HEAD_OWNER": "alice",
        "HEAD_BRANCH": "fix",
    }
    assert ag.main([], run=gh, environ=env, out=out) == 0
    return out.getvalue()


class PushTests(unittest.TestCase):
    def test_untrusted_push_dismisses_older_approvals(self):
        gh = FakeGitHub([review(1, MARK, "old"), review(2, BOB, "old")])
        push(gh, ALICE)
        self.assertEqual(gh.dismissed, [1, 2])

    def test_trusted_push_keeps_approvals(self):
        gh = FakeGitHub([review(1, MARK, "old"), review(2, BOB, "old")])
        log = push(gh, SEAN)
        self.assertEqual(gh.dismissed, [])
        self.assertIn("trusted maintainer seangoodvibes", log)

    def test_trusted_push_to_someone_elses_pr_keeps_approvals(self):
        # Alice's PR, Bob approved, Mark pushed a fixup: Bob's approval stays.
        gh = FakeGitHub([review(2, BOB, "old")], push_runs=[(7, ALICE)])
        push(gh, MARK)
        self.assertEqual(gh.dismissed, [])

    def test_approval_of_the_pushed_commit_is_kept(self):
        gh = FakeGitHub([review(1, MARK, "new")])
        push(gh, ALICE)
        self.assertEqual(gh.dismissed, [])

    def test_already_dismissed_and_other_reviews_are_ignored(self):
        gh = FakeGitHub(
            [
                review(1, MARK, "old", state="DISMISSED"),
                review(2, BOB, "old", state="COMMENTED"),
                review(3, CAROL, "old", state="CHANGES_REQUESTED"),
            ]
        )
        push(gh, ALICE)
        self.assertEqual(gh.dismissed, [])

    def test_untrusted_pusher_cannot_keep_own_approval(self):
        # Bob pushes to Alice's PR and his approval is of that very commit: not stale,
        # but he pushed it, so it can't count.
        gh = FakeGitHub([review(2, BOB, "new")])
        push(gh, BOB)
        self.assertEqual(gh.dismissed, [2])

    def test_pushes_to_other_prs_do_not_count(self):
        gh = FakeGitHub([review(2, BOB, "new")], push_runs=[(70, BOB), (17, BOB)])
        push(gh, ALICE, head="new")
        self.assertEqual(gh.dismissed, [])


class ReviewTests(unittest.TestCase):
    def test_untrusted_pusher_approving_is_dismissed(self):
        # Bob pushed to Alice's PR earlier, then approved it.
        gh = FakeGitHub([review(2, BOB, "head")], push_runs=[(7, ALICE), (7, BOB)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])

    def test_untrusted_reviewer_who_never_pushed_is_kept(self):
        gh = FakeGitHub([review(2, BOB, "head")], push_runs=[(7, ALICE)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [])

    def test_trusted_reviewer_who_pushed_is_kept(self):
        gh = FakeGitHub([review(1, MARK, "head")], push_runs=[(7, MARK)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [])

    def test_runs_list_not_needed_without_untrusted_approvals(self):
        gh = FakeGitHub([review(1, MARK, "head")])
        reviewed(gh)
        self.assertFalse(any("actions/workflows" in " ".join(c) for c in gh.calls))

    def test_no_open_pr(self):
        gh = FakeGitHub([], prs=[])
        self.assertIn("No open PR", reviewed(gh))


class ConfigTests(unittest.TestCase):
    def test_trusted_ids(self):
        self.assertEqual(
            ag.TRUSTED,
            {
                52469396: "m-m-adams",
                138174805: "seangoodvibes",
                122173759: "stellar-aria",
            },
        )

    def test_run_name_matches_push_title(self):
        workflow = (GITHUB_DIR / "workflows" / "approval-guard.yml").read_text()
        self.assertIn("format('Push to #{0} by {1}'", workflow)
        self.assertEqual(ag.PUSH_TITLE.format(number=0), "Push to #0 by ")

    def test_workflow_names_line_up(self):
        guard = (GITHUB_DIR / "workflows" / "approval-guard.yml").read_text()
        trigger = (GITHUB_DIR / "workflows" / "pr-reviewed.yml").read_text()
        self.assertIn('workflows: ["PR reviewed"]', guard)
        self.assertTrue(trigger.startswith("name: PR reviewed\n"))
        self.assertIn(
            ag.WORKFLOW_FILE, [p.name for p in (GITHUB_DIR / "workflows").iterdir()]
        )

    def test_guard_never_checks_out_pr_code(self):
        guard = (GITHUB_DIR / "workflows" / "approval-guard.yml").read_text()
        job = guard.split("\n  guard:\n", 1)[1]
        self.assertNotIn("ref:", job.replace("Never add `ref:`", ""))
        self.assertIn("persist-credentials: false", job)


if __name__ == "__main__":
    unittest.main()
