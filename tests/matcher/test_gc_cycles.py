# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
Tests that reference cycles through the matcher's objects are collected

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import gc
import unittest
import weakref

import pytest

from koskari.lib import Datum, DatumFrame, cons, demand, nil
from koskari.matcher import CAPTURE, LITERAL, MATCH, TEST_ANY, VALUE
from tests import needs_native_stack


pytestmark = pytest.mark.phase_infra


class Sentinel:
    pass


class TestMatcherGCCycles(unittest.TestCase):

    def _assert_collected(self, build):
        """
        build returns a sentinel held only through the cycle it made
        """

        ref = weakref.ref(build())
        gc.collect()
        self.assertIsNone(ref())


    def test_datum_cycle_is_collected(self):
        def build():
            s = Sentinel()
            d = Datum([s])
            d.datum.append(d)
            return s
        self._assert_collected(build)


    def test_datum_iter_cycle_is_collected(self):
        def build():
            s = Sentinel()
            box = [s]
            it = iter(Datum(cons(box, nil)))
            box.append(it)
            return s
        self._assert_collected(build)


    def test_captures_cycle_is_collected(self):
        def build():
            s = Sentinel()
            m = MATCH(CAPTURE("x", LITERAL(1))).build()
            r = demand(m)((1,))
            r["self"] = r
            r["sentinel"] = s
            return s
        self._assert_collected(build)


class Collecting:
    """
    Runs a full collection from its finalizer and counts the runs
    """

    finalized = 0


    def __del__(self):
        gc.collect()
        Collecting.finalized += 1


class TestDatumFrameRelease(unittest.TestCase):
    """
    A frame releasing its captures and its source is no longer among
    the collector's objects, so a collection started by a value's
    finalizer leaves it alone
    """

    def setUp(self):
        Collecting.finalized = 0


    def test_capture_finalizer_collects(self):
        frame = DatumFrame()
        frame["x"] = Collecting()
        del frame
        self.assertEqual(Collecting.finalized, 1)


    def test_match_capture_finalizer_collects(self):
        matcher = demand(MATCH(VALUE("x")).build())
        result = matcher(cons(Collecting(), nil))
        self.assertIsInstance(result, DatumFrame)
        del result
        self.assertEqual(Collecting.finalized, 1)


    def test_match_source_finalizer_collects(self):
        matcher = demand(MATCH(TEST_ANY()).build())
        result = matcher(cons(Collecting(), nil))
        self.assertIsInstance(result, DatumFrame)
        self.assertEqual(len(result), 0)
        del result
        self.assertEqual(Collecting.finalized, 1)


@needs_native_stack
class TestDeepDatumChainRelease(unittest.TestCase):
    """
    A Datum holding a Datum holding ..., each dealloc releasing the
    next, is dropped with bounded C stack, and the freelist it refills
    hands out sound Datums
    """

    DEPTH = 1000000

    def _drop_chain(self, depth, wrap):
        s = Sentinel()
        ref = weakref.ref(s)
        d = s
        del s
        for _ in range(depth):
            d = wrap(d)
        del d
        gc.collect()
        self.assertIsNone(ref())

        fresh = [Datum("pizza", "beer", "tacos") for _ in range(100)]
        for f in fresh:
            self.assertEqual(
                (f.datum, f.position, f.binding),
                ("pizza", "beer", "tacos"))


    def test_short_chain_through_datum(self):
        self._drop_chain(1000, Datum)


    def test_deep_chain_through_datum(self):
        self._drop_chain(self.DEPTH, Datum)


    def test_deep_chain_through_position(self):
        self._drop_chain(self.DEPTH, lambda d: Datum("pizza", d))


    def test_deep_chain_through_binding(self):
        self._drop_chain(self.DEPTH, lambda d: Datum("pizza", None, d))


# The end.
