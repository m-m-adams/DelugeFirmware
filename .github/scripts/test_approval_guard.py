#! /usr/bin/env python3
"""Unit tests for approval_guard.py and its workflow.

Run directly with:
    python3 .github/scripts/test_approval_guard.py
"""

import io
import json
import re
import subprocess
import sys
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))

import approval_guard as ag

GITHUB_DIR = Path(__file__).resolve().parents[1]
WORKFLOW = (GITHUB_DIR / "workflows" / "approval-guard.yml").read_text()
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


def sha(name):
    """A fake 40-character commit id."""
    return (name.encode().hex() + "0" * 40)[:40]


A, B, C, D = sha("a"), sha("b"), sha("c"), sha("d")


def user(uid):
    return {"id": uid, "login": LOGINS[uid]}


def review(rid, uid, commit, state="APPROVED", at="2026-12-10T00:00:00Z"):
    return {
        "id": rid,
        "user": user(uid),
        "commit_id": commit,
        "state": state,
        "submitted_at": at,
    }


def push_run(number, uid, before, after, at="2026-12-11T00:00:00Z"):
    return {
        "display_title": f"Push to #{number} by {LOGINS[uid]}: {before}..{after}",
        "actor": user(uid),
        "created_at": at,
    }


def base_run(number, uid, at="2026-12-11T00:00:00Z"):
    return {
        "display_title": f"Base of #{number} changed by {LOGINS[uid]}",
        "actor": user(uid),
        "created_at": at,
    }


def open_run(number, uid, head, at="2026-12-01T00:00:00Z"):
    return {
        "display_title": f"Open #{number} at {head} by {LOGINS[uid]}",
        "actor": user(uid),
        "created_at": at,
    }


def pr(number=7, head=C, state="open"):
    return {
        "number": number,
        "head": {"sha": head},
        "state": state,
        "base": {"ref": "main"},
        "created_at": "2026-12-01T00:00:00Z",
    }


class FakeGitHub:
    """Answers the gh calls approval_guard makes and records what it changes."""

    def __init__(
        self, reviews, runs=(), prs=None, fail_dismiss=False, total=None, opened=C
    ):
        self.reviews = list(reviews)
        # By default both test PRs were opened at C by Alice.
        opens = (
            [open_run(7, ALICE, opened), open_run(8, ALICE, opened)] if opened else []
        )
        self.runs = (
            opens
            + list(runs)
            + [
                {"display_title": "Check #7 (opened)", "actor": user(CAROL)},
                {
                    "display_title": "Check approvals after a review",
                    "actor": user(CAROL),
                },
            ]
        )
        self.prs = [pr()] if prs is None else prs
        self.fail_dismiss = fail_dismiss
        self.total = total
        self.dismissed = []
        self.statuses = []
        self.pages = []

    def __call__(self, args):
        path = next(a for a in args if a.startswith("repos/"))
        fields = dict(a.split("=", 1) for a in args if "=" in a and a != path)
        if m := re.fullmatch(
            rf"repos/{REPO}/pulls/(\d+)/reviews/(\d+)/dismissals", path
        ):
            assert args[args.index("-X") + 1] == "PUT"
            assert fields["event"] == "DISMISS"
            if self.fail_dismiss:
                raise subprocess.CalledProcessError(1, "gh", stderr="403 Forbidden")
            self.dismissed.append(int(m[2]))
            return "{}"
        if m := re.fullmatch(rf"repos/{REPO}/statuses/(\w+)", path):
            assert fields["context"] == "Approval guard"
            self.statuses.append((m[1], fields["state"]))
            return "{}"
        if re.fullmatch(rf"repos/{REPO}/pulls/\d+/reviews", path):
            return "\n".join(json.dumps(r) for r in self.reviews)
        if m := re.fullmatch(rf"repos/{REPO}/pulls/(\d+)", path):
            return json.dumps(next(p for p in self.prs if p["number"] == int(m[1])))
        if path == f"repos/{REPO}/pulls":
            assert fields["state"] == "open"
            return "\n".join(json.dumps(p) for p in self.prs)
        if path == f"repos/{REPO}/actions/workflows/{ag.WORKFLOW_FILE}/runs":
            assert fields["event"] == "pull_request_target"
            page = int(fields["page"])
            self.pages.append(page)
            assert fields["branch"] == "main"
            runs = [
                {"created_at": "2026-12-11T00:00:00Z", "head_branch": "main", **r}
                for r in self.runs
            ]
            return json.dumps(
                {
                    "total_count": self.total or len(runs),
                    "workflow_runs": runs[(page - 1) * 100 : page * 100],
                }
            )
        raise AssertionError(f"unexpected call {args}")


def event(gh, action="synchronize", actor=ALICE, before=B, after=C, base=False):
    out = io.StringIO()
    env = {
        "GITHUB_REPOSITORY": REPO,
        "MODE": "event",
        "PR_NUMBER": "7",
        "EVENT_ACTION": action,
        "ACTOR_ID": str(actor),
        "ACTOR_LOGIN": LOGINS[actor],
        "BEFORE": before,
        "AFTER": after,
        "HEAD_SHA": C,
        "BASE_CHANGED": "true" if base else "",
    }
    code = ag.main([], run=gh, environ=env, out=out)
    return code, out.getvalue()


def reviewed(gh):
    out = io.StringIO()
    env = {
        "GITHUB_REPOSITORY": REPO,
        "MODE": "review",
        "HEAD_OWNER": "alice",
        "HEAD_BRANCH": "fix",
    }
    return ag.main([], run=gh, environ=env, out=out), out.getvalue()


def queued(gh, ref="refs/heads/gh-readonly-queue/main/pr-7-0123abcd"):
    out = io.StringIO()
    env = {
        "GITHUB_REPOSITORY": REPO,
        "MODE": "merge_group",
        "MERGE_GROUP_HEAD_REF": ref,
    }
    return ag.main([], run=gh, environ=env, out=out), out.getvalue()


class PushTests(unittest.TestCase):
    def test_untrusted_push_dismisses_older_approvals(self):
        gh = FakeGitHub([review(1, MARK, B), review(2, BOB, B)])
        self.assertEqual(event(gh, actor=ALICE)[0], 0)
        self.assertEqual(gh.dismissed, [1, 2])
        self.assertEqual(gh.statuses, [(C, "success")])

    def test_trusted_push_keeps_approvals(self):
        gh = FakeGitHub([review(1, MARK, B), review(2, BOB, B)])
        event(gh, actor=SEAN)
        self.assertEqual(gh.dismissed, [])
        self.assertEqual(gh.statuses, [(C, "success")])

    def test_trusted_push_listed_in_runs_keeps_approvals(self):
        gh = FakeGitHub([review(2, BOB, B)], runs=[push_run(7, MARK, B, C)])
        event(gh, actor=MARK)
        self.assertEqual(gh.dismissed, [])

    def test_chain_of_trusted_pushes_keeps_approvals(self):
        gh = FakeGitHub(
            [review(2, BOB, A)],
            runs=[push_run(7, MARK, A, B), push_run(7, SEAN, B, C)],
        )
        reviewed(gh)
        self.assertEqual(gh.dismissed, [])

    def test_untrusted_push_earlier_in_chain_is_caught_later(self):
        # The run for Alice's push failed to dismiss; Mark pushes on top afterwards.
        gh = FakeGitHub([review(2, BOB, A)], runs=[push_run(7, ALICE, A, B)])
        event(gh, actor=MARK, before=B, after=C)
        self.assertEqual(gh.dismissed, [2])

    def test_unrecorded_push_breaks_the_chain(self):
        # A push nobody announced (another workflow's token, or while the PR was closed).
        gh = FakeGitHub([review(2, BOB, A)], runs=[push_run(7, MARK, B, C)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])

    def test_reopen_after_unrecorded_push(self):
        gh = FakeGitHub([review(2, BOB, B)])
        event(gh, action="reopened", actor=ALICE, before="", after="")
        self.assertEqual(gh.dismissed, [2])

    def test_force_push_by_trusted_maintainer_keeps_approvals(self):
        # Mark rebased the PR: C isn't a descendant of the approved commit A.
        gh = FakeGitHub([review(2, BOB, A)])
        event(gh, actor=MARK, before=A, after=C)
        self.assertEqual(gh.dismissed, [])

    def test_approval_of_the_head_is_kept(self):
        gh = FakeGitHub([review(1, MARK, C)])
        event(gh, actor=ALICE)
        self.assertEqual(gh.dismissed, [])

    def test_other_review_states_are_ignored(self):
        gh = FakeGitHub(
            [
                review(1, MARK, B, state="DISMISSED"),
                review(2, BOB, B, state="COMMENTED"),
                review(3, CAROL, B, state="CHANGES_REQUESTED"),
            ]
        )
        event(gh, actor=ALICE)
        self.assertEqual(gh.dismissed, [])

    def test_pushes_to_other_prs_do_not_count(self):
        gh = FakeGitHub(
            [review(2, BOB, B)],
            runs=[push_run(70, ALICE, B, C), push_run(17, BOB, A, B)],
        )
        event(gh, action="opened", actor=ALICE, before="", after="")
        self.assertEqual(gh.dismissed, [2])  # no record for #7's own push to C
        gh = FakeGitHub([review(2, BOB, C)], runs=[push_run(17, BOB, A, C)])
        event(gh, action="opened", actor=ALICE, before="", after="")
        self.assertEqual(gh.dismissed, [])


class HeadRecordTests(unittest.TestCase):
    def test_approval_of_unrecorded_head_is_dismissed(self):
        # Someone pushed C and deleted the guard's run for it, then approved C.
        gh = FakeGitHub([review(2, BOB, C)], opened=None)
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])

    def test_opened_event_records_the_head(self):
        gh = FakeGitHub([review(2, BOB, C)], opened=None)
        event(gh, action="opened", actor=ALICE, before="", after="")
        self.assertEqual(gh.dismissed, [])

    def test_open_record_is_not_a_push(self):
        # Opening at C doesn't link C to an approval of anything else.
        gh = FakeGitHub([review(2, BOB, B)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])


class ForgedRecordTests(unittest.TestCase):
    def test_runs_from_other_branches_are_ignored(self):
        # A PR into a branch with an edited copy of the workflow could title its run
        # like a trusted push.
        forged = {**push_run(7, MARK, B, C), "head_branch": "evil"}
        gh = FakeGitHub([review(2, BOB, B)], runs=[forged])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])


class SelfApprovalTests(unittest.TestCase):
    def test_untrusted_pusher_cannot_approve(self):
        # Bob pushed to Alice's PR, then approved the result.
        gh = FakeGitHub([review(2, BOB, C)], runs=[push_run(7, BOB, B, C)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])

    def test_current_pusher_cannot_keep_approval(self):
        gh = FakeGitHub([review(2, BOB, C)])
        event(gh, actor=BOB)
        self.assertEqual(gh.dismissed, [2])

    def test_untrusted_reviewer_who_never_pushed_is_kept(self):
        gh = FakeGitHub([review(2, BOB, C)], runs=[push_run(7, ALICE, B, C)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [])

    def test_trusted_reviewer_who_pushed_is_kept(self):
        gh = FakeGitHub([review(1, MARK, C)], runs=[push_run(7, MARK, B, C)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [])


class BaseChangeTests(unittest.TestCase):
    def test_untrusted_base_change_dismisses(self):
        gh = FakeGitHub([review(2, BOB, C)])
        event(gh, action="edited", actor=ALICE, before="", after="", base=True)
        self.assertEqual(gh.dismissed, [2])

    def test_recorded_base_change_after_approval_still_counts_later(self):
        gh = FakeGitHub([review(2, BOB, C)], runs=[base_run(7, ALICE)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])

    def test_base_change_before_approval_is_fine(self):
        gh = FakeGitHub(
            [review(2, BOB, C, at="2026-12-12T00:00:00Z")], runs=[base_run(7, ALICE)]
        )
        reviewed(gh)
        self.assertEqual(gh.dismissed, [])

    def test_trusted_base_change_keeps(self):
        gh = FakeGitHub([review(2, BOB, C)])
        event(gh, action="edited", actor=MARK, before="", after="", base=True)
        self.assertEqual(gh.dismissed, [])

    def test_title_edit_is_not_a_base_change(self):
        gh = FakeGitHub([review(2, BOB, C)])
        event(gh, action="edited", actor=ALICE, before="", after="")
        self.assertEqual(gh.dismissed, [])


class FailClosedTests(unittest.TestCase):
    def test_failed_dismissal_fails_the_status(self):
        gh = FakeGitHub([review(1, MARK, B)], fail_dismiss=True)
        code, log = event(gh, actor=ALICE)
        self.assertEqual(code, 1)
        self.assertEqual(gh.statuses, [(C, "failure")])
        self.assertIn("::error::", log)

    def test_too_many_runs_fails_the_status(self):
        gh = FakeGitHub([review(1, MARK, B)], total=ag.MAX_RUNS + 1)
        code, _ = event(gh, actor=MARK)
        self.assertEqual(code, 1)
        self.assertEqual(gh.statuses, [(C, "failure")])

    def test_reads_every_page_of_runs(self):
        filler = [push_run(99, ALICE, A, B)] * 150
        gh = FakeGitHub([review(2, BOB, B)], runs=filler + [push_run(7, ALICE, B, C)])
        reviewed(gh)
        self.assertEqual(gh.pages, [1, 2])
        self.assertEqual(gh.dismissed, [2])

    def test_closed_pr_is_skipped(self):
        gh = FakeGitHub([review(1, MARK, B)], prs=[pr(state="closed")])
        self.assertEqual(event(gh)[0], 0)
        self.assertEqual((gh.dismissed, gh.statuses), ([], []))


class ReviewModeTests(unittest.TestCase):
    def test_stale_approval_after_push_is_dismissed(self):
        # Approved from a page that still showed B, after Alice pushed C.
        gh = FakeGitHub([review(2, BOB, B)], runs=[push_run(7, ALICE, B, C)])
        reviewed(gh)
        self.assertEqual(gh.dismissed, [2])

    def test_every_pr_from_the_branch_is_checked(self):
        gh = FakeGitHub(
            [review(2, BOB, C)], prs=[pr(7), pr(8)], runs=[push_run(8, BOB, B, C)]
        )
        reviewed(gh)
        self.assertEqual(gh.statuses, [(C, "success"), (C, "success")])
        self.assertEqual(gh.dismissed, [2])

    def test_no_open_pr(self):
        gh = FakeGitHub([], prs=[])
        self.assertIn("No open PR", reviewed(gh)[1])


class MergeQueueTests(unittest.TestCase):
    def test_queue_fails_on_stale_approval(self):
        gh = FakeGitHub([review(2, BOB, B)], runs=[push_run(7, ALICE, B, C)])
        self.assertEqual(queued(gh)[0], 1)
        self.assertEqual(gh.statuses, [])

    def test_queue_passes_clean_pr(self):
        gh = FakeGitHub([review(2, BOB, C)])
        self.assertEqual(queued(gh)[0], 0)

    def test_queue_ref_without_pr_number(self):
        self.assertEqual(queued(FakeGitHub([]), ref="refs/heads/main")[0], 1)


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

    def test_run_names_match_record_patterns(self):
        self.assertIn("format('Push to #{0} by {1}: {2}..{3}'", WORKFLOW)
        self.assertIn("format('Base of #{0} changed by {1}'", WORKFLOW)
        self.assertIn("format('Open #{0} at {1} by {2}'", WORKFLOW)
        self.assertTrue(ag.OPEN_TITLE.match(open_run(7, MARK, A)["display_title"]))
        self.assertTrue(ag.PUSH_TITLE.match(push_run(7, MARK, A, B)["display_title"]))
        self.assertTrue(ag.BASE_TITLE.match(base_run(7, MARK)["display_title"]))

    def test_queue_job_name_is_the_status_context(self):
        self.assertIn(f"    name: {ag.STATUS_CONTEXT}\n", WORKFLOW)

    def test_workflow_names_line_up(self):
        trigger = (GITHUB_DIR / "workflows" / "pr-reviewed.yml").read_text()
        self.assertIn('workflows: ["PR reviewed"]', WORKFLOW)
        self.assertTrue(trigger.startswith("name: PR reviewed\n"))
        self.assertTrue((GITHUB_DIR / "workflows" / ag.WORKFLOW_FILE).exists())

    def test_no_concurrency_group(self):
        self.assertNotIn("\nconcurrency:", WORKFLOW)

    def test_write_jobs_never_check_out_pr_code(self):
        for job in ("guard", "queue"):
            body = WORKFLOW.split(f"\n  {job}:\n", 1)[1].split("\n  # ", 1)[0]
            self.assertNotIn("ref:", body.replace("Never add `ref:`", ""))
            self.assertIn("persist-credentials: false", body)

    def test_actions_pinned_by_sha(self):
        for line in re.findall(r"- uses: (\S+)", WORKFLOW):
            self.assertRegex(line, r"@[0-9a-f]{40}$")


if __name__ == "__main__":
    unittest.main()
