# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
tests.lib.test_transform_exhaustion

A transform that has reported its end stays ended and does not read
its source again, even when the source would yield more. The sources
here end once, yield again, and end for good.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import unittest

import pytest

from koskari.lib import (
    FormalsSpec, KosAccumulate, KosBatched, KosChain, KosCompress,
    KosCycle, KosDemandIterator, KosDropWhile, KosFilter, KosFilterFalse,
    KosISlice, KosMap, KosPairwise, KosStarMap, KosTakeWhile, KosZip,
    KosZipLongest)
import koskari.lib
from tests.lib.opcode import build_expr


pytestmark = pytest.mark.phase_lib


chain_from_iterable = getattr(koskari.lib, "chain-from-iterable")


MENU = ("pizza", "beer")
LATER = ("tacos", "pizza")


class Returning:
    """
    The steps of a source that ends after its first items, yields its
    later items when asked again, and then ends for good. steps counts
    every time it is asked.
    """

    def __init__(self, first=MENU, later=LATER):
        self.first = list(first)
        self.later = list(later)
        self.ended = False
        self.steps = 0

    def step(self):
        self.steps += 1
        if self.first:
            return (self.first.pop(0),)
        if not self.ended:
            self.ended = True
            return None
        if self.later:
            return (self.later.pop(0),)
        return None


class ReturningAsync(Returning):
    """
    An async iterator over the steps
    """

    def __aiter__(self):
        return self

    async def __anext__(self):
        got = self.step()
        if got is None:
            raise StopAsyncIteration
        return got[0]


class ReturningSync(Returning):
    """
    A sync iterator over the steps
    """

    def __iter__(self):
        return self

    def __next__(self):
        got = self.step()
        if got is None:
            raise StopIteration
        return got[0]


def always(x):
    return True


def never(x):
    return False


def join(a, b):
    return f"{a} {b}"


class ExhaustionCases:
    """
    One case per provider, over the source kind and the drive the
    concrete class gives
    """

    source = None

    async def drain(self, transform, limit=8):
        raise NotImplementedError

    async def check_ends(self, build, expected, **source_args):
        """
        The transform yields expected, then nothing, and the second
        drain does not ask the source
        """

        src = self.source(**source_args)
        transform = build(src)
        self.assertEqual(await self.drain(transform), expected)
        asked = src.steps
        self.assertEqual(await self.drain(transform), [])
        self.assertEqual(src.steps, asked)

    async def test_map(self):
        await self.check_ends(lambda s: KosMap(str.upper, s),
                              ["PIZZA", "BEER"])

    async def test_map_row_first_source(self):
        await self.check_ends(lambda s: KosMap(join, s, ["one"] * 8),
                              ["pizza one", "beer one"])

    async def test_map_row_later_source(self):
        await self.check_ends(lambda s: KosMap(join, ["one"] * 8, s),
                              ["one pizza", "one beer"])

    async def test_filter_truthiness(self):
        await self.check_ends(lambda s: KosFilter(None, s),
                              ["pizza", "beer"])

    async def test_filter_predicate(self):
        await self.check_ends(lambda s: KosFilter(always, s),
                              ["pizza", "beer"])

    async def test_filterfalse(self):
        await self.check_ends(lambda s: KosFilterFalse(never, s),
                              ["pizza", "beer"])

    async def test_zip(self):
        await self.check_ends(lambda s: KosZip(s),
                              [("pizza",), ("beer",)])

    async def test_zip_first_source(self):
        await self.check_ends(lambda s: KosZip(s, range(8)),
                              [("pizza", 0), ("beer", 1)])

    async def test_zip_later_source(self):
        await self.check_ends(lambda s: KosZip(range(8), s),
                              [(0, "pizza"), (1, "beer")])

    async def test_zip_strict(self):
        await self.check_ends(lambda s: KosZip(s, strict=True),
                              [("pizza",), ("beer",)])

    async def test_zip_strict_sources_end_together(self):
        await self.check_ends(
            lambda s: KosZip(s, ReturningAsync(), strict=True),
            [("pizza", "pizza"), ("beer", "beer")])

    async def test_compress_data(self):
        await self.check_ends(lambda s: KosCompress(s, [1] * 8),
                              ["pizza", "beer"])

    async def test_compress_selectors(self):
        await self.check_ends(lambda s: KosCompress(range(8), s),
                              [0, 1])

    async def test_accumulate(self):
        await self.check_ends(lambda s: KosAccumulate(s),
                              ["pizza", "pizzabeer"])

    async def test_batched_end_on_a_batch_boundary(self):
        await self.check_ends(lambda s: KosBatched(s, 2),
                              [("pizza", "beer")])

    async def test_batched_short_last_batch(self):
        await self.check_ends(lambda s: KosBatched(s, 3),
                              [("pizza", "beer")])

    async def test_dropwhile(self):
        await self.check_ends(lambda s: KosDropWhile(never, s),
                              ["pizza", "beer"])

    async def test_dropwhile_dropping_everything(self):
        await self.check_ends(lambda s: KosDropWhile(always, s), [])

    async def test_takewhile(self):
        await self.check_ends(lambda s: KosTakeWhile(always, s),
                              ["pizza", "beer"])

    async def test_starmap(self):
        await self.check_ends(
            lambda s: KosStarMap(join, s),
            ["pizza one", "beer two"],
            first=[("pizza", "one"), ("beer", "two")],
            later=[("tacos", "three")])

    async def test_islice(self):
        await self.check_ends(lambda s: KosISlice(s, 8),
                              ["pizza", "beer"])

    async def test_islice_skipping_past_the_end(self):
        await self.check_ends(lambda s: KosISlice(s, 5, None), [])

    async def test_pairwise(self):
        await self.check_ends(lambda s: KosPairwise(s),
                              [("pizza", "beer")])

    async def test_pairwise_single_element(self):
        await self.check_ends(lambda s: KosPairwise(s), [],
                              first=["pizza"])

    async def test_chain(self):
        await self.check_ends(lambda s: KosChain(s),
                              ["pizza", "beer"])

    async def test_chain_reaches_the_source_after_one_that_ended(self):
        await self.check_ends(
            lambda s: KosChain(s, ReturningAsync(["tacos"]), ["beer"]),
            ["pizza", "beer", "tacos", "beer"])

    async def test_chain_from_iterable_series(self):
        await self.check_ends(
            lambda s: chain_from_iterable(s),
            ["pizza", "beer", "tacos"],
            first=[["pizza", "beer"], ["tacos"]],
            later=[["pizza"]])

    async def test_zip_longest(self):
        await self.check_ends(lambda s: KosZipLongest(s),
                              [("pizza",), ("beer",)])

    async def test_zip_longest_fills_past_the_source_that_ended(self):
        await self.check_ends(
            lambda s: KosZipLongest(s, ["tacos"] * 4),
            [("pizza", "tacos"), ("beer", "tacos"),
             (None, "tacos"), (None, "tacos")])

    async def test_cycle_empty_source(self):
        await self.check_ends(lambda s: KosCycle(s), [], first=[])

    async def test_cycle_replays_without_asking_the_source(self):
        src = self.source()
        cycle = KosCycle(src)
        self.assertEqual(await self.drain(cycle, limit=5),
                         ["pizza", "beer", "pizza", "beer", "pizza"])
        asked = src.steps
        self.assertEqual(await self.drain(cycle, limit=3),
                         ["beer", "pizza", "beer"])
        self.assertEqual(src.steps, asked)

    async def test_zip_strict_shorter_later_source_raises(self):
        z = KosZip(["pizza", "beer", "tacos"], self.source(), strict=True)
        with self.assertRaises(ValueError):
            await self.drain(z)

    async def test_zip_strict_longer_later_source_raises(self):
        z = KosZip(self.source(), ["pizza", "beer", "tacos"], strict=True)
        with self.assertRaises(ValueError):
            await self.drain(z)


class TestAsyncSourceAsyncDrive(ExhaustionCases,
                                unittest.IsolatedAsyncioTestCase):
    """
    An async source, stepped through the transform's async iteration
    """

    source = ReturningAsync

    async def drain(self, transform, limit=8):
        out = []
        async for item in transform:
            out.append(item)
            if len(out) >= limit:
                break
        return out


class TestAsyncSourceSyncDrive(ExhaustionCases,
                               unittest.IsolatedAsyncioTestCase):
    """
    An async source that never suspends, stepped through the
    transform's sync iteration
    """

    source = ReturningAsync

    async def drain(self, transform, limit=8):
        out = []
        for item in transform:
            out.append(item)
            if len(out) >= limit:
                break
        return out

    async def test_demand_iterator(self):
        await self.check_ends(lambda s: KosDemandIterator(s),
                              ["pizza", "beer"])


class TestSyncSourceAsyncDrive(ExhaustionCases,
                               unittest.IsolatedAsyncioTestCase):
    """
    A sync source, stepped through the transform's async iteration
    """

    source = ReturningSync
    drain = TestAsyncSourceAsyncDrive.drain


class TestSyncSourceSyncDrive(ExhaustionCases,
                              unittest.IsolatedAsyncioTestCase):
    """
    A sync source, stepped through the transform's sync iteration
    """

    source = ReturningSync
    drain = TestAsyncSourceSyncDrive.drain

    async def test_demand_iterator(self):
        await self.check_ends(lambda s: KosDemandIterator(s),
                              ["pizza", "beer"])


def stop_at_beer(item):
    if item == "beer":
        raise StopIteration
    return item.upper()


class TestMapTruncation(unittest.IsolatedAsyncioTestCase):
    """
    A mapped function's StopIteration truncates the drain and is not
    the map's end: the map goes on from its source, and ends for good
    at the source's own end
    """

    async def check_resumes(self, src, drain):
        m = KosMap(stop_at_beer, src)
        self.assertEqual(await drain(self, m), ["PIZZA"])
        self.assertEqual(await drain(self, m), ["TACOS"])
        asked = src.steps
        self.assertEqual(await drain(self, m), [])
        self.assertEqual(src.steps, asked)

    async def test_async_source_async_drive(self):
        await self.check_resumes(
            ReturningAsync(first=["pizza", "beer", "tacos"]),
            TestAsyncSourceAsyncDrive.drain)

    async def test_sync_source_async_drive(self):
        await self.check_resumes(
            ReturningSync(first=["pizza", "beer", "tacos"]),
            TestAsyncSourceAsyncDrive.drain)

    async def test_sync_source_sync_drive(self):
        await self.check_resumes(
            ReturningSync(first=["pizza", "beer", "tacos"]),
            TestAsyncSourceSyncDrive.drain)

    async def test_async_source_sync_drive(self):
        await self.check_resumes(
            ReturningAsync(first=["pizza", "beer", "tacos"]),
            TestAsyncSourceSyncDrive.drain)


def keep_until_beer(item):
    if item == "beer":
        raise StopIteration
    return True


def drop_until_beer(item):
    if item == "beer":
        raise StopIteration
    return False


def join_until_beer(a, b):
    if "beer" in (a, b):
        raise StopIteration
    return f"{a} {b}"


def koskari_calling(fn):
    """
    A koskari function of fn's parameters that returns fn applied to
    them, so the transform's call installs a frame and what fn raises
    leaves that frame, rather than coming back from a call into Python
    """

    names = fn.__code__.co_varnames[:fn.__code__.co_argcount]
    rows = [["CONST", fn]]
    rows.extend(["FAST", slot] for slot in range(len(names)))
    rows.append(["CALL", len(names)])
    rows.append(["RETURN", 1])
    code, base_ns = build_expr(rows, local_syms=names)
    return code.function(FormalsSpec(names, None, ())(), base_ns)


class FunctionStopCases:
    """
    A StopIteration raised by the function a transform calls ends that
    iteration and not the transform, as it does for Python's own map,
    filter and itertools: the next iteration goes on from the source.
    One case per provider that calls a function, over the source kind,
    the drive and the kind of function the concrete class gives.
    """

    source = None

    async def drain(self, transform, limit=8):
        raise NotImplementedError

    def function(self, fn):
        """
        The function a case gives its transform: fn itself, a Python
        function
        """

        return fn

    async def check_drains(self, build, drains,
                           items=("pizza", "beer", "tacos")):
        src = self.source(first=items, later=[])
        transform = build(src)
        for expected in drains:
            self.assertEqual(await self.drain(transform), expected)

    async def test_map(self):
        await self.check_drains(
            lambda s: KosMap(self.function(stop_at_beer), s),
            [["PIZZA"], ["TACOS"], []])

    async def test_map_row(self):
        await self.check_drains(
            lambda s: KosMap(self.function(join_until_beer), s, ["one"] * 8),
            [["pizza one"], ["tacos one"], []])

    async def test_filter(self):
        await self.check_drains(
            lambda s: KosFilter(self.function(keep_until_beer), s),
            [["pizza"], ["tacos"], []])

    async def test_filterfalse(self):
        await self.check_drains(
            lambda s: KosFilterFalse(self.function(drop_until_beer), s),
            [["pizza"], ["tacos"], []])

    async def test_starmap(self):
        await self.check_drains(
            lambda s: KosStarMap(self.function(join_until_beer), s),
            [["pizza one"], ["tacos three"], []],
            items=[("pizza", "one"), ("beer", "two"), ("tacos", "three")])

    async def test_accumulate(self):
        await self.check_drains(
            lambda s: KosAccumulate(s, self.function(join_until_beer)),
            [["pizza"], ["pizza tacos"], []])

    async def test_takewhile(self):
        await self.check_drains(
            lambda s: KosTakeWhile(self.function(keep_until_beer), s),
            [["pizza"], ["tacos"], []])

    async def test_dropwhile(self):
        await self.check_drains(
            lambda s: KosDropWhile(self.function(drop_until_beer), s),
            [[], ["pizza", "tacos"], []],
            items=("beer", "pizza", "tacos"))


class TestFunctionStopAsyncSourceSyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningAsync
    drain = TestAsyncSourceSyncDrive.drain


class TestFunctionStopAsyncSourceAsyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningAsync
    drain = TestAsyncSourceAsyncDrive.drain


class TestFunctionStopSyncSourceSyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningSync
    drain = TestAsyncSourceSyncDrive.drain


class TestFunctionStopSyncSourceAsyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningSync
    drain = TestAsyncSourceAsyncDrive.drain


class TestKoskariFunctionStopAsyncSourceSyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):
    """
    The function is a koskari function, whose StopIteration leaves its
    frame and reaches the drive from the evaluator
    """

    source = ReturningAsync
    drain = TestAsyncSourceSyncDrive.drain
    function = staticmethod(koskari_calling)


class TestKoskariFunctionStopAsyncSourceAsyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningAsync
    drain = TestAsyncSourceAsyncDrive.drain
    function = staticmethod(koskari_calling)


class TestKoskariFunctionStopSyncSourceSyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningSync
    drain = TestAsyncSourceSyncDrive.drain
    function = staticmethod(koskari_calling)


class TestKoskariFunctionStopSyncSourceAsyncDrive(
        FunctionStopCases, unittest.IsolatedAsyncioTestCase):

    source = ReturningSync
    drain = TestAsyncSourceAsyncDrive.drain
    function = staticmethod(koskari_calling)


class TestNestedTransforms(unittest.IsolatedAsyncioTestCase):
    """
    A transform whose source is a transform: the inner one's end is
    the outer one's, and neither asks again
    """

    async def test_map_over_filter(self):
        src = ReturningAsync()
        inner = KosFilter(None, src)
        outer = KosMap(str.upper, inner)
        self.assertEqual([item async for item in outer], ["PIZZA", "BEER"])
        asked = src.steps
        self.assertEqual([item async for item in outer], [])
        self.assertEqual([item async for item in inner], [])
        self.assertEqual(src.steps, asked)


# The end.
