import unittest
from datetime import datetime
from unittest.mock import patch

import retention


OLD = "2024-02-29T11:59:59Z"
BOUNDARY = "2024-02-29T12:00:00Z"
BEFORE = datetime.fromisoformat(BOUNDARY)
PRE = dict(id=1, draft=False, prerelease=True, tag_name="rc", published_at=OLD)
ARCHIVE = dict(id=2, name="ChihayaScaling-2024-01-01-dev-build-1.2-x64.zip",
               created_at=OLD, updated_at=OLD)


class Retention(unittest.TestCase):
    def test_dates(self):
        self.assertEqual(retention.cutoff(datetime.fromisoformat("2024-05-31T12:00:00Z")), BEFORE)
        self.assertEqual(retention.cutoff(datetime(2024, 1, 31)), datetime(2023, 10, 31))
        self.assertTrue(retention.old(OLD, BEFORE))
        self.assertFalse(retention.old(BOUNDARY, BEFORE))
        self.assertFalse(retention.old(None, BEFORE))

    @patch("retention.api")
    def test_releases(self, api):
        for change in [dict(draft=True), dict(prerelease=False), dict(published_at=BOUNDARY)]:
            self.assertFalse(retention.candidates(PRE | change, BEFORE))
        api.assert_not_called()
        api.side_effect = [[ARCHIVE], [dict(ARCHIVE, id=i) for i in range(100)],
                           [dict(ARCHIVE, id=101, updated_at=BOUNDARY)]]
        self.assertEqual(retention.candidates(PRE, BEFORE), {"releases/1"})
        self.assertFalse(retention.candidates(PRE, BEFORE))
        api.assert_called_with("releases/1/assets?per_page=100&page=2")

    @patch("retention.api")
    def test_channel(self, api):
        stable = dict(ARCHIVE, id=3, name="ChihayaScaling-nightly-x64.zip")
        api.return_value = [ARCHIVE, stable, dict(ARCHIVE, id=4, name="other.zip"),
                            dict(ARCHIVE, id=5, updated_at=BOUNDARY)]
        nightly = dict(PRE, tag_name="nightly")
        self.assertEqual(retention.candidates(nightly, BEFORE), {"releases/assets/2"})
        api.return_value = dict(stable, id=2)
        self.assertFalse(retention.candidates(nightly, BEFORE, "releases/assets/2"))

    @patch("retention.api")
    def test_preview_and_promotion(self, api):
        pages = [{"artifacts": [ARCHIVE]}, [PRE], []]
        api.side_effect = pages
        retention.run(BEFORE, False)
        self.assertEqual(api.call_count, 3)
        api.side_effect = pages + [None, dict(PRE, prerelease=False)]
        retention.run(BEFORE, True)
        self.assertEqual(api.call_args_list[6].args, ("actions/artifacts/2", "DELETE"))
        api.assert_called_with("releases/1")

    @patch("retention.api")
    def test_failure(self, api):
        api.side_effect = [{"artifacts": []}, [PRE], [], PRE, [], OSError("denied")]
        with self.assertRaises(RuntimeError):
            retention.run(BEFORE, True)
        api.assert_called_with("releases/1", "DELETE")


if __name__ == "__main__":
    unittest.main(buffer=True)
