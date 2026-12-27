"""Tests for the multi-endpoint simulator argument handling."""

import unittest

from tools.can_multi_node_sim import parse_endpoints


class MultiNodeSimTests(unittest.TestCase):
    def test_parse_endpoints(self):
        self.assertEqual(
            parse_endpoints("1:0, 2:7"),
            [(1, 0), (2, 7)],
        )

    def test_duplicate_endpoint_rejected(self):
        with self.assertRaises(ValueError):
            parse_endpoints("1:0,1:0")

    def test_out_of_range_endpoint_rejected(self):
        with self.assertRaises(ValueError):
            parse_endpoints("16:0")


if __name__ == "__main__":
    unittest.main()
