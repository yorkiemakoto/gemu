"""Offline decoder controls. Synthetic records never enter the guest or its logs."""
import unittest

from wake import BLOCK, CAPACITY, EVENT, HEADER, READY, RUNNING, Event, classify, events

TOKEN = 0x1200
JOB = dict(token=1, waiter=47, parks=1, blocked=0, released=0)


def row(kind, state=RUNNING, block_by=0, pending=0, wake_by=0, detail=0):
    return Event(0, ord(kind), 1, 47, TOKEN, state, block_by, pending, wake_by, detail)


def buffer(rows, dropped=0):
    return (HEADER.pack(0x50345731, len(rows), dropped, 0, 47) +
            b"".join(EVENT.pack(*r._replace(index=i)) for i, r in enumerate(rows)) +
            bytes((CAPACITY - len(rows)) * EVENT.size))


EARLY = [row("A", pending=1), row("W", READY, pending=1), row("L", READY, pending=1, wake_by=TOKEN),
         row("E", pending=1, wake_by=TOKEN), row("C"), row("T", detail=1)]
BLOCKED = [row("A"), row("E"), row("B", BLOCK, TOKEN), row("W", BLOCK, TOKEN),
           row("R", READY), row("T", detail=1)]


class TestWake(unittest.TestCase):
    def test_distinct_paths(self):
        self.assertEqual(classify(events(buffer(EARLY)), JOB, TOKEN)["outcome"], "preblock-consumed")
        self.assertEqual(classify(BLOCKED, JOB, TOKEN)["outcome"], "blocked-lock-sample-miss")
        observed = BLOCKED.copy()
        observed[3] = observed[3]._replace(detail=1)
        job = dict(JOB, blocked=1, released=1)
        self.assertEqual(classify(observed, job, TOKEN)["outcome"], "blocked-release")
        with self.assertRaisesRegex(ValueError, "sample mismatch"):
            classify(EARLY, job, TOKEN)

    def test_bad_edges(self):
        for reason, i, changes in [
            ("wrong wake", 1, dict(token=TOKEN+4)),
            ("wrong ticket", 3, dict(ticket=2)),
            ("wrong ticket", 1, dict(pid=48)),
            ("missing matching", 2, dict(pending=0)),
            ("missing matching", 3, dict(wake_by=TOKEN+4)),
            ("pre-existing", 1, dict(pending=1, wake_by=TOKEN)),
            ("not cleared", 4, dict(pending=1, wake_by=TOKEN)),
            ("missing return", 5, dict(detail=2)),
        ]:
            rows = EARLY.copy()
            rows[i] = rows[i]._replace(**changes)
            with self.subTest(changes=changes), self.assertRaisesRegex(ValueError, reason):
                classify(rows, JOB, TOKEN)

    def test_missing_or_extra(self):
        for reason, rows in [
            ("missing or unexpected", EARLY[1:]),
            ("not consumed", EARLY[:4]+EARLY[5:]),
            ("duplicate consumption", EARLY[:5]+EARLY[4:]),
            ("expired", BLOCKED[:3]+[row("X")]+BLOCKED[3:]),
            ("intervening", EARLY[:3]+[row("O")]+EARLY[3:]),
            ("missing or unexpected", BLOCKED[:4]+BLOCKED[5:]),
            ("missing or unexpected", EARLY[:-1]),
        ]:
            with self.subTest(reason=reason), self.assertRaisesRegex(ValueError, reason):
                classify(rows, JOB, TOKEN)

    def test_capture_integrity(self):
        valid = buffer(EARLY)
        for raw in [valid[:-1], buffer(EARLY, dropped=1),
                    HEADER.pack(0x50345731, 5, 0, 0, 47)+valid[HEADER.size:],
                    valid[:HEADER.size]+EVENT.pack(*EARLY[0]._replace(index=1))+
                    valid[HEADER.size+EVENT.size:]]:
            with self.assertRaises(ValueError):
                events(raw)


if __name__ == "__main__":
    unittest.main()
