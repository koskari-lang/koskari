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
tests.reproducers.test_wind_across_yield

A dyn-wind and a dyn-with around a yield. The generator's yield leaves
the extent, so its after segment or exit runs before the consumer has
the value, innermost first; the next step enters it again, outermost
first, before the body continues. Each segment runs with the chain as
it stands outside its own extent. A try, a finally and a plain with run
nothing at a yield. A coroutine suspended in an await is not a yield:
nothing runs until it is closed

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import gc
import sys
import unittest

import pytest

from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(import-from asyncio sleep)
(import sys)


(def winder [log]
  (dyn-wind
    (before: (log.append "in"))
    (body: (yield 1) (yield 2))
    (after: (log.append "out")))
  (yield 3))


(def collect [gen log]
  (for-each [x gen]
    (log.append x))
  log)


(def step [it log]
  (try
    (log.append (next it))
    ([e ValueError] (log.append (+ "raised:" (str e))))))


(def stepped [log]
  (var it (winder log))
  (step it log)
  (step it log)
  (step it log)
  log)


(def after_raises [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (yield 1)
        ([e KeyError] (log.append "inner-caught")))
      (log.append "resumed"))
    (after:
      (log.append "out")
      (raise (ValueError "after")))))


(def after_caught [log]
  (try
    (dyn-wind
      (before: (log.append "in"))
      (body:
        (try
          (yield 1)
          ([e ValueError] (log.append "inner-caught")))
        (log.append "resumed"))
      (after:
        (log.append "out")
        (raise (ValueError "after"))))
    ([e ValueError]
      (log.append "outer-caught")
      (yield "recovered"))))


(def stepped_after_raises [log]
  (var it (after_raises log))
  (step it log)
  log)


(def nested [log fail]
  (dyn-wind
    (before: (log.append "a-in"))
    (body:
      (dyn-wind
        (before:
          (log.append "b-in")
          (if (fail.count "b") (raise (ValueError "b")) None))
        (body:
          (dyn-wind
            (before:
              (log.append "c-in")
              (if (fail.count "c") (raise (ValueError "c")) None))
            (body:
              (try
                (yield 1)
                ([e ValueError] (log.append "body-caught")))
              (yield 2))
            (after: (log.append "c-out"))))
        (after: (log.append "b-out"))))
    (after: (log.append "a-out"))))


(def stepped_nested [log fail which]
  (var it (nested log fail))
  (step it log)
  (fail.append which)
  (step it log)
  log)


(def closed [log]
  (var it (winder log))
  (step it log)
  (it.aclose)
  log)


(def catcher [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (yield 1)
        ([e ValueError]
          (log.append "caught")
          (yield 2))))
    (after: (log.append "out"))))


(def flagged [log fail]
  (dyn-wind
    (before: (log.append "in"))
    (body: (yield 1) (yield 2))
    (after:
      (log.append "out")
      (if (fail.count "after") (raise (ValueError "after")) None))))


(def waiter [log]
  (dyn-wind
    (before: (log.append "in"))
    (body: (await (Suspender)))
    (after: (log.append "out"))))


(def positions [log]
  (dyn-wind
    (before: (log.append #("outer-in" (parameterq p "unset"))))
    (body:
      (parameterize [[p "gen"]]
        (dyn-wind
          (before: (log.append #("inner-in" (parameterq p "unset"))))
          (body: (yield 1) (yield 2))
          (after: (log.append #("inner-out" (parameterq p "unset")))))))
    (after: (log.append #("outer-out" (parameterq p "unset"))))))


(def positions_stepped [log]
  (var it (positions log))
  (parameterize [[p "c1"]]
    (next it)
    (log.append #("consumer" (parameterq p "unset"))))
  (parameterize [[p "c2"]]
    (next it)
    (log.append #("consumer" (parameterq p "unset"))))
  log)


(def delegating [log]
  (log.append "start")
  (yield-from (winder log))
  (yield 4))


(def wrapping [log]
  (dyn-wind
    (before: (log.append "wrap-in"))
    (body: (yield-from (winder log)))
    (after: (log.append "wrap-out")))
  (yield 4))


(def sleepy [log]
  (dyn-wind
    (before: (sleep 0) (log.append "in"))
    (body: (yield 1) (yield 2))
    (after: (log.append "out"))))


(def managed [log]
  (dyn-with [c (Ctx log)]
    (yield 1)
    (yield 2))
  (yield 3))


(def flaky [log fail]
  (try
    (dyn-with [c (Flaky log fail)]
      (yield 1)
      (yield 2))
    ([e ValueError]
      (log.append (+ "caught:" (str e)))
      (yield "recovered"))))


(def local_only [log]
  (with [c (Ctx log)]
    (try
      (begin (yield 1) (yield 2))
      (finally: (log.append "finally"))))
  (yield 3))


(def gated [log gate]
  (dyn-wind
    (before:
      (log.append "in")
      (if (gate.count "await") (await (Suspender)) None))
    (body: (yield 1) (yield 2))
    (after: (log.append "out"))))


(def collect_gated [log gate]
  (for-each [x (gated log gate)]
    (log.append x)
    (gate.append "await"))
  log)


(def deepening [log]
  (dyn-wind
    (before: (log.append "a-in"))
    (body:
      (yield 1)
      (dyn-wind
        (before: (log.append "b-in"))
        (body: (yield 2))
        (after: (log.append "b-out"))))
    (after: (log.append "a-out"))))


(def managed_slow [log]
  (dyn-with [c (SlowCtx log)]
    (yield 1)
    (yield 2))
  (yield 3))


(def slow_after [log]
  (dyn-wind
    (before: (log.append "in"))
    (body: (yield 1) (yield 2))
    (after: (log.append "out") (await (Suspender)) (log.append "out2"))))


(def self_stepping [log box]
  (dyn-wind
    (before:
      (log.append "in")
      (try (next (item box 0))
        ([e RuntimeError] (log.append "in-refused"))))
    (body: (yield 1) (yield 2))
    (after:
      (log.append "out")
      (try (next (item box 0))
        ([e RuntimeError] (log.append "out-refused"))))))


(def between_param [log fail]
  (dyn-wind
    (before:
      (log.append #("outer-in" (parameterq p "unset")))
      (if (fail.count "outer-in") (raise (ValueError "outer-in")) None))
    (body:
      (parameterize [[p "gen"]]
        (dyn-wind
          (before:
            (log.append #("inner-in" (parameterq p "unset")))
            (if (fail.count "inner-in") (raise (ValueError "inner-in")) None))
          (body: (yield 1) (yield 2))
          (after:
            (log.append #("inner-out" (parameterq p "unset")))
            (if (fail.count "inner-out")
              (raise (ValueError "inner-out")) None)))))
    (after:
      (log.append #("outer-out" (parameterq p "unset")))
      (if (fail.count "outer-out") (raise (ValueError "outer-out")) None))))


(def between_try [log fail]
  (dyn-wind
    (before:
      (log.append #("outer-in" (repr (item (sys.exc_info) 1))))
      (if (fail.count "outer-in") (raise (ValueError "outer-in")) None))
    (body:
      (try
        (raise (KeyError "held"))
        ([e KeyError]
          (dyn-wind
            (before:
              (log.append #("inner-in" (repr (item (sys.exc_info) 1))))
              (if (fail.count "inner-in")
                (raise (ValueError "inner-in")) None))
            (body: (yield 1) (yield 2))
            (after:
              (log.append #("inner-out" (repr (item (sys.exc_info) 1))))
              (if (fail.count "inner-out")
                (raise (ValueError "inner-out")) None))))))
    (after:
      (log.append #("outer-out" (repr (item (sys.exc_info) 1))))
      (if (fail.count "outer-out") (raise (ValueError "outer-out")) None))))


(def caught_between [log fail]
  (dyn-wind
    (before: (log.append #("outer-in" (parameterq p "unset"))))
    (body:
      (try
        (parameterize [[p "gen"]]
          (dyn-wind
            (before:
              (log.append #("inner-in" (parameterq p "unset")))
              (if (fail.count "inner-in")
                (raise (ValueError "inner-in")) None))
            (body: (yield 1) (yield 2))
            (after:
              (log.append #("inner-out" (parameterq p "unset")))
              (if (fail.count "inner-out")
                (raise (ValueError "inner-out")) None))))
        ([e ValueError]
          (log.append #("gen-caught" (str e) (parameterq p "unset")))
          (yield "recovered"))))
    (after: (log.append #("outer-out" (parameterq p "unset"))))))


(def flaky_between [log fail]
  (dyn-wind
    (before: (log.append #("outer-in" (parameterq p "unset"))))
    (body:
      (parameterize [[p "gen"]]
        (dyn-with [c (Flaky log fail)]
          (yield 1)
          (yield 2))))
    (after: (log.append #("outer-out" (parameterq p "unset"))))))


(def two_steps [it log fail which]
  (parameterize [[p "c1"]]
    (log.append (next it)))
  (fail.append which)
  (parameterize [[p "c2"]]
    (try
      (log.append (next it))
      ([e ValueError]
        (log.append
          #("caught" (str e) (parameterq p "unset") (repr e.__context__))))))
  (log.append #("after" (parameterq p "unset") (repr (item (sys.exc_info) 1))))
  log)


(def receiver [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (var x (yield 1))
      (log.append #("got" x))
      (var y (yield 2))
      (log.append #("got" y)))
    (after: (log.append "out"))))


(def receiver_slow [log]
  (dyn-wind
    (before: (sleep 0) (log.append "in"))
    (body:
      (var x (yield 1))
      (log.append #("got" x))
      (yield 2))
    (after: (log.append "out"))))


(def receiver_wrapped [log]
  (dyn-wind
    (before: (log.append "wrap-in"))
    (body: (yield-from (receiver log)))
    (after: (log.append "wrap-out"))))


(def catcher_seen [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (yield 1)
        ([e ValueError]
          (log.append #("caught" (str e) (repr e.__context__)))
          (yield 2))))
    (after: (log.append "out"))))


(def catcher_handling [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (raise (KeyError "held"))
        ([k KeyError]
          (try
            (yield 1)
            ([e ValueError]
              (log.append #("caught" (str e) (repr e.__context__)))
              (yield 2))))))
    (after: (log.append "out"))))


(def send_two [g log]
  (log.append (await (g.__anext__)))
  (log.append (await (g.asend "a")))
  (try
    (log.append (await (g.asend "b")))
    ([e StopAsyncIteration] (log.append "done")))
  log)


(def throw_one [g log]
  (log.append (await (g.__anext__)))
  (log.append (await (g.athrow (ValueError "thrown"))))
  log)


(def throw_one_handling [g log]
  (log.append (await (g.__anext__)))
  (try
    (raise (IndexError "thrower"))
    ([i IndexError]
      (log.append (await (g.athrow (ValueError "thrown"))))))
  log)


(def recorded [log]
  (dyn-with [c (Recorder log "gen")]
    (try
      (yield 1)
      ([e ValueError]
        (log.append "caught")
        (yield 2)))))


(def close_one [g log]
  (log.append (await (g.__anext__)))
  (await (g.aclose))
  log)


(def answering [log]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (var x (yield 1))
      (log.append #("got" x))
      (try
        (yield 2)
        ([e ValueError]
          (log.append #("caught" (str e)))
          (yield 3))))
    (after: (log.append "out"))))


(def awaits_wound [g log]
  (dyn-wind
    (before: (log.append "caller-in"))
    (body:
      (dyn-with [c (Recorder log "caller")]
        (log.append (await (g.__anext__)))
        (log.append (await (g.asend "a")))
        (log.append (await (g.athrow (ValueError "thrown"))))
        (await (g.aclose))
        (log.append "closed")))
    (after: (log.append "caller-out")))
  log)


(def awaits_positions [g log]
  (parameterize [[p "c1"]]
    (log.append (await (g.__anext__)))
    (log.append #("consumer" (parameterq p "unset"))))
  (parameterize [[p "c2"]]
    (log.append (await (g.asend "a")))
    (log.append #("consumer" (parameterq p "unset"))))
  log)
"""


WOUND = ["in", "out", 1, "in", "out", 2, "in", "out", 3]

HELD = "KeyError('held')"

FIRST_PARAM = [
    ("outer-in", "c1"), ("inner-in", "gen"),
    ("inner-out", "gen"), ("outer-out", "c1"), 1]

FIRST_TRY = [
    ("outer-in", "None"), ("inner-in", HELD),
    ("inner-out", HELD), ("outer-out", "None"), 1]

LEFT = [("after", "unset", "None")]

RECEIVED = [
    "in", "out", 1, "in", ("got", "a"), "out", 2,
    "in", ("got", "b"), "out", "done"]

RECEIVED_SLOW = [
    "in", "out", 1, "in", ("got", "a"), "out", 2, "in", "out", "done"]

RECEIVED_WRAPPED = [
    "wrap-in", "in", "out", "wrap-out", 1,
    "wrap-in", "in", ("got", "a"), "out", "wrap-out", 2,
    "wrap-in", "in", ("got", "b"), "out", "wrap-out", "done"]

RECORDED = [("gen", "enter"), ("gen", "exit", None)]


class Ctx:
    """
    A context manager that logs its enter and its exit
    """

    def __init__(self, log):
        self.log = log


    def __enter__(self):
        self.log.append("enter")
        return self


    def __exit__(self, exc_type, exc, tb):
        self.log.append("exit")
        return False


class Flaky:
    """
    A context manager whose enter or exit raises once its name is in
    fail
    """

    def __init__(self, log, fail):
        self.log = log
        self.fail = fail


    def __enter__(self):
        self.log.append("enter")
        if "enter" in self.fail:
            raise ValueError("enter")
        return self


    def __exit__(self, exc_type, exc, tb):
        self.log.append("exit")
        if "exit" in self.fail:
            raise ValueError("exit")
        return False


class Suspender:
    """
    A Python awaitable that suspends once with "suspended" and
    completes with "woken"
    """

    def __await__(self):
        yield "suspended"
        return "woken"


class Settling:
    """
    A Python awaitable that suspends once with "suspended", then logs
    its tag and completes with False
    """

    def __init__(self, log, tag):
        self.log = log
        self.tag = tag


    def __await__(self):
        yield "suspended"
        self.log.append(self.tag)
        return False


class SlowCtx:
    """
    A context manager whose enter and exit each log, then hand back an
    awaitable that suspends once
    """

    def __init__(self, log):
        self.log = log


    def __enter__(self):
        self.log.append("enter")
        return Settling(self.log, "entered")


    def __exit__(self, exc_type, exc, tb):
        self.log.append("exit")
        return Settling(self.log, "exited")


class Recorder:
    """
    A context manager that logs its enter, and its exit with the name of
    the exception type it is handed, or None
    """

    def __init__(self, log, tag):
        self.log = log
        self.tag = tag


    def __enter__(self):
        self.log.append((self.tag, "enter"))
        return self


    def __exit__(self, exc_type, exc, tb):
        name = None if exc_type is None else exc_type.__name__
        self.log.append((self.tag, "exit", name))
        return False


class Unraisables:
    """
    Collects sys.unraisablehook reports for the extent of a block
    """

    def __init__(self):
        self.seen = []


    def __enter__(self):
        self.prior = sys.unraisablehook
        sys.unraisablehook = lambda u: self.seen.append(u.exc_value)
        return self


    def __exit__(self, *exc):
        sys.unraisablehook = self.prior
        return False


async def load():
    """
    The module of generators under test, with its Python helpers
    """

    module = new_module("wind_across_yield")
    vars(module)["__file__"] = "<wind_across_yield>"
    vars(module).update(
        Ctx=Ctx, Flaky=Flaky, Suspender=Suspender, SlowCtx=SlowCtx,
        Recorder=Recorder)
    await load_module_source_async(module, SRC)
    return module


async def outcome(awaitable):
    """
    Collapse an await into a comparable tuple
    """

    try:
        return ("value", await awaitable)
    except BaseException as exc:
        return ("raise", type(exc).__name__, str(exc))


async def drain(gen, log):
    """
    Step gen from Python to its end, logging each value after the
    segments its yield ran
    """

    async for value in gen:
        log.append(value)
    return log


async def consume_gated(gen, gate):
    """
    Step gen from Python to its end, setting the gate after each value,
    and return the values
    """

    values = []
    async for value in gen:
        values.append(value)
        gate.append("await")
    return values


async def asend_two(gen, log):
    """
    Step gen from Python to its first yield, then send "a" and "b",
    logging each value after the segments its step ran, and "done"
    when the generator ends
    """

    log.append(await gen.__anext__())
    log.append(await gen.asend("a"))
    try:
        log.append(await gen.asend("b"))
    except StopAsyncIteration:
        log.append("done")
    return log


async def turns(count):
    """
    Let the running loop run its ready callbacks count times
    """

    for _ in range(count):
        await asyncio.sleep(0)


class TestWindAcrossYield(unittest.IsolatedAsyncioTestCase):
    """
    A yield leaves the dynamic extents around it and the next step
    enters them again
    """

    async def asyncSetUp(self):
        self.mod = await load()


    async def test_for_each_runs_the_segments_at_every_yield(self):
        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.winder(log), log), WOUND)


    async def test_next_runs_the_segments_at_every_yield(self):
        self.assertEqual(await self.mod.stepped([]), WOUND)


    async def test_python_step_runs_the_segments_at_every_yield(self):
        log = []
        self.assertEqual(await drain(self.mod.winder(log), log), WOUND)


    async def test_after_raising_is_caught_inside_its_extent(self):
        """
        An after segment raising at a yield is raised at the yield: a
        try in the body catches it before one around the dyn-wind is
        asked, the value is never presented, the body goes on to its
        end, and the segment does not run a second time
        """

        expect = ["in", "out", "inner-caught", "resumed"]

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.after_caught(log), log), expect)

        log = []
        self.assertEqual(await drain(self.mod.after_caught(log), log), expect)


    async def test_after_raising_uncaught_reaches_the_consumer(self):
        """
        The try in the body names another exception type, so nothing in
        the generator catches the after segment's
        """

        self.assertEqual(
            await self.mod.stepped_after_raises([]),
            ["in", "out", "raised:after"])

        log = []
        gen = self.mod.after_raises(log)
        self.assertEqual(
            await outcome(gen.__anext__()), ("raise", "ValueError", "after"))
        self.assertEqual(log, ["in", "out"])
        self.assertEqual(
            await outcome(gen.__anext__()),
            ("raise", "StopAsyncIteration", ""))
        self.assertEqual(log, ["in", "out"])


    async def test_before_raising_with_two_extents_outside(self):
        """
        A before segment raising at re-entry is raised at the yield.
        At the first yield the body's try catches it: the body goes on
        to its next yield, which leaves only the two extents that were
        entered. At that yield nothing catches it: the segment's own
        after does not run, the two extents entered before it unwind,
        and the exception reaches the step
        """

        first = ["a-in", "b-in", "c-in", "c-out", "b-out", "a-out", 1]
        caught = ["a-in", "b-in", "c-in", "body-caught", "b-out", "a-out"]
        failed = ["a-in", "b-in", "c-in", "b-out", "a-out"]

        self.assertEqual(
            await self.mod.stepped_nested([], [], "c"),
            first + caught + [2])

        log = []
        fail = []
        gen = self.mod.nested(log, fail)
        self.assertEqual(await gen.__anext__(), 1)
        fail.append("c")
        del log[:]
        self.assertEqual(await outcome(gen.__anext__()), ("value", 2))
        self.assertEqual(log, caught)
        del log[:]
        self.assertEqual(
            await outcome(gen.__anext__()), ("raise", "ValueError", "c"))
        self.assertEqual(log, failed)
        self.assertEqual(
            await outcome(gen.__anext__()),
            ("raise", "StopAsyncIteration", ""))
        self.assertEqual(log, failed)


    async def test_before_raising_with_one_extent_outside(self):
        first = ["a-in", "b-in", "c-in", "c-out", "b-out", "a-out", 1]
        caught = ["a-in", "b-in", "body-caught", "a-out"]
        failed = ["a-in", "b-in", "a-out"]

        self.assertEqual(
            await self.mod.stepped_nested([], [], "b"),
            first + caught + [2])

        log = []
        fail = []
        gen = self.mod.nested(log, fail)
        self.assertEqual(await gen.__anext__(), 1)
        fail.append("b")
        del log[:]
        self.assertEqual(await outcome(gen.__anext__()), ("value", 2))
        self.assertEqual(log, caught)
        del log[:]
        self.assertEqual(
            await outcome(gen.__anext__()), ("raise", "ValueError", "b"))
        self.assertEqual(log, failed)


    async def test_close_at_a_yield_runs_each_segment_once(self):
        expect = ["in", "out", 1, "in", "out"]

        self.assertEqual(await self.mod.closed([]), expect)

        log = []
        gen = self.mod.winder(log)
        log.append(await gen.__anext__())
        await gen.aclose()
        self.assertEqual(log, expect)


    async def test_drop_under_a_loop_closes_in_a_task(self):
        """
        A generator dropped at a yield inside a dyn-wind while the loop
        runs is handed to the loop's finalizer hook: nothing runs at the
        drop, and the aclose the hook schedules enters the extent and
        leaves it once when the loop runs it
        """

        log = []
        gen = self.mod.winder(log)
        log.append(await gen.__anext__())
        with Unraisables() as reports:
            del gen
            gc.collect()
            self.assertEqual(log, ["in", "out", 1])
            await turns(5)
        self.assertEqual(log, ["in", "out", 1, "in", "out"])
        self.assertEqual(reports.seen, [])


    async def test_drop_under_a_loop_awaits_in_its_segment(self):
        """
        The close a loop's finalizer hook schedules runs as a task, so a
        before segment that awaits at the close's re-entry completes and
        the after segment runs
        """

        log = []
        gen = self.mod.sleepy(log)
        log.append(await gen.__anext__())
        with Unraisables() as reports:
            del gen
            gc.collect()
            self.assertEqual(log, ["in", "out", 1])
            await turns(5)
        self.assertEqual(log, ["in", "out", 1, "in", "out"])
        self.assertEqual(reports.seen, [])


    async def test_throw_at_a_yield_enters_before_it_raises(self):
        log = []
        gen = self.mod.catcher(log)
        self.assertEqual(await gen.__anext__(), 1)
        self.assertEqual(await gen.athrow(ValueError("thrown")), 2)
        self.assertEqual(log, ["in", "out", "in", "caught", "out"])
        self.assertEqual(
            await outcome(gen.__anext__()),
            ("raise", "StopAsyncIteration", ""))
        self.assertEqual(
            log, ["in", "out", "in", "caught", "out", "in", "out"])


    async def test_throw_uncaught_runs_each_segment_once(self):
        log = []
        gen = self.mod.winder(log)
        self.assertEqual(await gen.__anext__(), 1)
        self.assertEqual(
            await outcome(gen.athrow(KeyError("thrown"))),
            ("raise", "KeyError", "'thrown'"))
        self.assertEqual(log, ["in", "out", "in", "out"])


    async def test_coroutine_closed_in_an_await_runs_only_the_after(self):
        """
        An await is not a yield: the extent stays entered while the
        coroutine is suspended, and closing it runs the after segment
        with no re-entry
        """

        log = []
        coro = self.mod.waiter(log)
        self.assertEqual(coro.send(None), "suspended")
        self.assertEqual(log, ["in"])
        coro.close()
        self.assertEqual(log, ["in", "out"])


    async def test_coroutine_dropped_in_an_await_runs_only_the_after(self):
        log = []
        coro = self.mod.waiter(log)
        self.assertEqual(coro.send(None), "suspended")
        with Unraisables() as reports:
            del coro
            gc.collect()
        self.assertEqual(log, ["in", "out"])
        self.assertEqual(reports.seen, [])


    async def test_each_segment_sees_the_parameter_of_its_position(self):
        """
        The outer dyn-wind is outside the generator's parameterize, so
        its segments read the consumer's cell of that step; the inner
        one is inside it and reads the generator's
        """

        self.assertEqual(await self.mod.positions_stepped([]), [
            ("outer-in", "c1"), ("inner-in", "gen"),
            ("inner-out", "gen"), ("outer-out", "c1"),
            ("consumer", "c1"),
            ("outer-in", "c2"), ("inner-in", "gen"),
            ("inner-out", "gen"), ("outer-out", "c2"),
            ("consumer", "c2"),
        ])


    async def finished(self, gen, log):
        """
        Assert gen is done and that stepping it runs no segment
        """

        del log[:]
        self.assertEqual(
            await outcome(gen.__anext__()),
            ("raise", "StopAsyncIteration", ""))
        self.assertEqual(log, [])


    async def test_inner_after_raising_with_a_parameterize_between(self):
        """
        The parameterize between the two dyn-winds is still in effect
        for the inner after segment that raises; the raise unwinds it,
        so the outer after segment and the step's handler read the
        binding of the step
        """

        log = []
        fail = []
        gen = self.mod.between_param(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "inner-out"),
            FIRST_PARAM + [
                ("outer-in", "c2"), ("inner-in", "gen"),
                ("inner-out", "gen"), ("outer-out", "c2"),
                ("caught", "inner-out", "c2", "None"),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_outer_after_raising_with_a_parameterize_between(self):
        """
        The parameterize between the two dyn-winds is out when the outer
        after segment raises at a yield: that segment and the step's
        handler read the binding of the step, and the generator is done
        """

        log = []
        fail = []
        gen = self.mod.between_param(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "outer-out"),
            FIRST_PARAM + [
                ("outer-in", "c2"), ("inner-in", "gen"),
                ("inner-out", "gen"), ("outer-out", "c2"),
                ("caught", "outer-out", "c2", "None"),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_inner_before_raising_with_a_parameterize_between(self):
        """
        The parameterize is back in effect for the inner before segment
        that raises at re-entry; the raise unwinds it, the inner after
        segment does not run, and the outer one reads the binding of
        the step
        """

        log = []
        fail = []
        gen = self.mod.between_param(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "inner-in"),
            FIRST_PARAM + [
                ("outer-in", "c2"), ("inner-in", "gen"),
                ("outer-out", "c2"),
                ("caught", "inner-in", "c2", "None"),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_outer_before_raising_with_a_parameterize_between(self):
        """
        The outer before segment that raises at re-entry reads the
        binding of the step, the parameterize inside it is never put
        back, no after segment runs, and the generator is done
        """

        log = []
        fail = []
        gen = self.mod.between_param(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "outer-in"),
            FIRST_PARAM + [
                ("outer-in", "c2"),
                ("caught", "outer-in", "c2", "None"),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_inner_after_raising_with_a_handling_try_between(self):
        """
        The try between the two dyn-winds is still handling its
        exception for the inner after segment that raises, which is the
        new exception's context; the raise ends the handler, the outer
        after segment it then runs sees that new exception as the one
        it is handling, and the step sees no handled exception
        """

        raised_out = "ValueError('inner-out')"

        log = []
        fail = []
        gen = self.mod.between_try(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "inner-out"),
            FIRST_TRY + [
                ("outer-in", "None"), ("inner-in", HELD),
                ("inner-out", HELD), ("outer-out", raised_out),
                ("caught", "inner-out", "c2", HELD),
            ] + LEFT)
        await self.finished(gen, log)

        log = []
        fail = []
        gen = self.mod.between_try(log, fail)
        self.assertEqual(await gen.__anext__(), 1)
        fail.append("inner-out")
        del log[:]
        with self.assertRaises(ValueError) as raised:
            await gen.__anext__()
        self.assertEqual(str(raised.exception), "inner-out")
        self.assertEqual(repr(raised.exception.__context__), HELD)
        self.assertEqual(log, [
            ("outer-in", "None"), ("inner-in", HELD),
            ("inner-out", HELD), ("outer-out", raised_out)])
        self.assertIsNone(sys.exc_info()[1])
        await self.finished(gen, log)


    async def test_outer_after_raising_with_a_handling_try_between(self):
        """
        The handling try between the two dyn-winds is out when the outer
        after segment raises at a yield, and that segment sees no
        handled exception. Its exception is raised at the yield, which
        is inside the handler, so the handled exception is its context,
        as it is for a throw there; the step sees no handled exception
        afterwards
        """

        log = []
        fail = []
        gen = self.mod.between_try(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "outer-out"),
            FIRST_TRY + [
                ("outer-in", "None"), ("inner-in", HELD),
                ("inner-out", HELD), ("outer-out", "None"),
                ("caught", "outer-out", "c2", HELD),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_inner_before_raising_with_a_handling_try_between(self):
        """
        The try is handling its exception again for the inner before
        segment that raises at re-entry, which is the new exception's
        context; the raise ends the handler before the outer after
        segment runs, which sees that new exception as the one it is
        handling
        """

        raised_in = "ValueError('inner-in')"

        log = []
        fail = []
        gen = self.mod.between_try(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "inner-in"),
            FIRST_TRY + [
                ("outer-in", "None"), ("inner-in", HELD),
                ("outer-out", raised_in),
                ("caught", "inner-in", "c2", HELD),
            ] + LEFT)
        await self.finished(gen, log)

        log = []
        fail = []
        gen = self.mod.between_try(log, fail)
        self.assertEqual(await gen.__anext__(), 1)
        fail.append("inner-in")
        del log[:]
        with self.assertRaises(ValueError) as raised:
            await gen.__anext__()
        self.assertEqual(str(raised.exception), "inner-in")
        self.assertEqual(repr(raised.exception.__context__), HELD)
        self.assertEqual(log, [
            ("outer-in", "None"), ("inner-in", HELD),
            ("outer-out", raised_in)])
        self.assertIsNone(sys.exc_info()[1])
        await self.finished(gen, log)


    async def test_outer_before_raising_with_a_handling_try_between(self):
        """
        The outer before segment that raises at re-entry sees no handled
        exception. Its exception is raised at the yield, which is inside
        the handler, so the handled exception is its context, as it is
        for a throw there; the inner segments do not run, and the
        generator is done
        """

        log = []
        fail = []
        gen = self.mod.between_try(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "outer-in"),
            FIRST_TRY + [
                ("outer-in", "None"),
                ("caught", "outer-in", "c2", HELD),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_raise_between_winders_caught_in_the_generator(self):
        """
        A try between the two dyn-winds, outside the parameterize,
        catches a raise from the inner segments with the parameterize
        unwound; the generator yields again from the handler, leaving
        the outer dyn-wind, and finishes at the next step
        """

        for which, ran in (
                ("inner-out", [("inner-in", "gen"), ("inner-out", "gen")]),
                ("inner-in", [("inner-in", "gen")])):
            log = []
            fail = []
            gen = self.mod.caught_between(log, fail)
            self.assertEqual(
                await self.mod.two_steps(gen, log, fail, which),
                FIRST_PARAM + [("outer-in", "c2")] + ran + [
                    ("gen-caught", which, "c2"), ("outer-out", "c2"),
                    "recovered",
                ] + LEFT)
            del log[:]
            self.assertEqual(
                await outcome(gen.__anext__()),
                ("raise", "StopAsyncIteration", ""))
            self.assertEqual(
                log, [("outer-in", "unset"), ("outer-out", "unset")])


    async def test_dyn_with_raising_with_a_parameterize_between(self):
        """
        An exit at a yield and an enter at re-entry that raise inside a
        parameterize inside a dyn-wind: the raise unwinds the
        parameterize, and the outer after segment reads the binding of
        the step
        """

        first = [("outer-in", "c1"), "enter", "exit", ("outer-out", "c1"), 1]

        log = []
        fail = []
        gen = self.mod.flaky_between(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "exit"),
            first + [
                ("outer-in", "c2"), "enter", "exit", ("outer-out", "c2"),
                ("caught", "exit", "c2", "None"),
            ] + LEFT)
        await self.finished(gen, log)

        log = []
        fail = []
        gen = self.mod.flaky_between(log, fail)
        self.assertEqual(
            await self.mod.two_steps(gen, log, fail, "enter"),
            first + [
                ("outer-in", "c2"), "enter", ("outer-out", "c2"),
                ("caught", "enter", "c2", "None"),
            ] + LEFT)
        await self.finished(gen, log)


    async def test_yield_from_winds_the_inner_generator(self):
        expect = ["start"] + WOUND + [4]

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.delegating(log), log), expect)

        log = []
        self.assertEqual(await drain(self.mod.delegating(log), log), expect)


    async def test_yield_from_inside_a_dyn_wind_winds_both(self):
        """
        The inner generator leaves its extent at its yield and the
        outer one at its emit; the next step enters the outer, then the
        inner
        """

        step = ["wrap-in", "in", "out", "wrap-out"]
        expect = (
            ["wrap-in", "in", "out", "wrap-out", 1]
            + step + [2]
            + step + [3]
            + ["wrap-in", "wrap-out", 4])

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.wrapping(log), log), expect)

        log = []
        self.assertEqual(await drain(self.mod.wrapping(log), log), expect)


    async def test_python_step_awaits_in_a_before_segment(self):
        log = []
        self.assertEqual(
            await drain(self.mod.sleepy(log), log),
            ["in", "out", 1, "in", "out", 2, "in", "out"])


    async def test_dyn_with_exits_and_enters_at_every_yield(self):
        expect = ["enter", "exit", 1, "enter", "exit", 2, "enter", "exit", 3]

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.managed(log), log), expect)

        log = []
        self.assertEqual(await drain(self.mod.managed(log), log), expect)


    async def test_dyn_with_exit_raising_at_a_yield(self):
        """
        An exit that raises at a yield raises from its dyn-with, as an
        after segment does: the value is never presented and the exit
        does not run again
        """

        expect = ["enter", "exit", "caught:exit", "recovered"]

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.flaky(log, ["exit"]), log),
            expect)

        log = []
        self.assertEqual(
            await drain(self.mod.flaky(log, ["exit"]), log), expect)


    async def test_dyn_with_enter_raising_at_re_entry(self):
        """
        An enter that raises at re-entry never enters its body, and its
        exit does not run for it
        """

        log = []
        fail = []
        gen = self.mod.flaky(log, fail)
        self.assertEqual(await gen.__anext__(), 1)
        fail.append("enter")
        self.assertEqual(await gen.__anext__(), "recovered")
        self.assertEqual(log, ["enter", "exit", "enter", "caught:enter"])
        self.assertEqual(
            await outcome(gen.__anext__()),
            ("raise", "StopAsyncIteration", ""))
        self.assertEqual(log, ["enter", "exit", "enter", "caught:enter"])


    async def test_dyn_with_close_at_a_yield_exits_with_generator_exit(self):
        """
        A close at a yield inside a dyn-with enters it again, raises
        GeneratorExit at the yield, and hands that to the exit, which
        runs once, from Koskari and from Python
        """

        expect = RECORDED + [
            1, ("gen", "enter"), ("gen", "exit", "GeneratorExit")]

        log = []
        gen = self.mod.recorded(log)
        self.assertEqual(await self.mod.close_one(gen, log), expect)
        await self.finished(gen, log)

        log = []
        gen = self.mod.recorded(log)
        log.append(await gen.__anext__())
        self.assertIsNone(await gen.aclose())
        self.assertEqual(log, expect)
        await self.finished(gen, log)


    async def test_dyn_with_throw_caught_at_a_yield(self):
        """
        An exception thrown at a yield inside a dyn-with is raised once
        the enter has run; the generator catches it inside the dyn-with
        and yields again, which hands the exit no exception
        """

        log = []
        gen = self.mod.recorded(log)
        log.append(await gen.__anext__())
        log.append(await gen.athrow(ValueError("thrown")))
        self.assertEqual(log, RECORDED + [
            1, ("gen", "enter"), "caught", ("gen", "exit", None), 2])
        del log[:]
        self.assertEqual(
            await outcome(gen.__anext__()),
            ("raise", "StopAsyncIteration", ""))
        self.assertEqual(log, RECORDED)
        await self.finished(gen, log)


    async def test_dyn_with_throw_uncaught_exits_with_the_exception(self):
        """
        An exception thrown at a yield inside a dyn-with that the
        generator does not catch is handed to the exit, which runs once,
        and reaches the thrower
        """

        log = []
        gen = self.mod.recorded(log)
        log.append(await gen.__anext__())
        self.assertEqual(
            await outcome(gen.athrow(KeyError("thrown"))),
            ("raise", "KeyError", "'thrown'"))
        self.assertEqual(log, RECORDED + [
            1, ("gen", "enter"), ("gen", "exit", "KeyError")])
        await self.finished(gen, log)


    async def test_with_and_finally_run_nothing_at_a_yield(self):
        expect = ["enter", 1, 2, "finally", "exit", 3]

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.local_only(log), log), expect)

        log = []
        self.assertEqual(await drain(self.mod.local_only(log), log), expect)


    async def test_a_later_yield_under_more_winders(self):
        """
        The second yield is under two dyn-winds, the first under one:
        each yield leaves every extent around it and each step enters
        them again, outermost first
        """

        expect = [
            "a-in", "a-out", 1,
            "a-in", "b-in", "b-out", "a-out", 2,
            "a-in", "b-in", "b-out", "a-out"]

        log = []
        self.assertEqual(
            await self.mod.collect(self.mod.deepening(log), log), expect)

        log = []
        self.assertEqual(await drain(self.mod.deepening(log), log), expect)


    async def test_segment_stepping_its_own_generator_is_refused(self):
        """
        A segment that steps the generator it winds is refused as a
        re-entrant step is: at the first entry, at each yield's leave
        and at each step's re-entry. The generator goes on undisturbed
        """

        seg = ["in", "in-refused", "out", "out-refused"]
        expect = seg + [1] + seg + [2] + seg

        log = []
        box = []
        gen = self.mod.self_stepping(log, box)
        box.append(gen)
        self.assertEqual(await self.mod.collect(gen, log), expect)

        log = []
        box = []
        gen = self.mod.self_stepping(log, box)
        box.append(gen)
        self.assertEqual(await drain(gen, log), expect)


    async def test_send_is_delivered_after_the_before_segment(self):
        """
        A value sent at a yield inside a dyn-wind is the value of the
        yield once the before segment has run, from Koskari and from
        Python
        """

        log = []
        self.assertEqual(
            await self.mod.send_two(self.mod.receiver(log), log),
            RECEIVED)

        log = []
        self.assertEqual(
            await asend_two(self.mod.receiver(log), log), RECEIVED)


    async def test_send_is_held_while_the_before_segment_awaits(self):
        """
        A before segment that awaits at re-entry does not lose the
        value sent: it is the value of the yield once the segment has
        finished, from Koskari and from Python
        """

        log = []
        self.assertEqual(
            await self.mod.send_two(self.mod.receiver_slow(log), log),
            RECEIVED_SLOW)

        log = []
        self.assertEqual(
            await asend_two(self.mod.receiver_slow(log), log),
            RECEIVED_SLOW)


    async def test_send_through_a_wound_delegation(self):
        """
        A value sent to a generator delegating from inside a dyn-wind
        to a generator whose yield is inside its own dyn-wind enters
        the outer extent, then the inner one, and is the inner yield's
        value
        """

        log = []
        self.assertEqual(
            await self.mod.send_two(self.mod.receiver_wrapped(log), log),
            RECEIVED_WRAPPED)

        log = []
        self.assertEqual(
            await asend_two(self.mod.receiver_wrapped(log), log),
            RECEIVED_WRAPPED)


    async def test_koskari_throw_at_a_yield_enters_before_it_raises(self):
        """
        An exception thrown from Koskari at a yield inside a dyn-wind is
        raised there once the before segment has run; the handler in the
        generator catches it with no context, whatever the thrower is
        handling
        """

        caught = ("caught", "thrown", "None")
        expect = ["in", "out", 1, "in", caught, "out", 2]

        log = []
        self.assertEqual(
            await self.mod.throw_one(self.mod.catcher_seen(log), log),
            expect)

        log = []
        self.assertEqual(
            await self.mod.throw_one_handling(
                self.mod.catcher_seen(log), log),
            expect)

        log = []
        gen = self.mod.catcher_seen(log)
        log.append(await gen.__anext__())
        log.append(await gen.athrow(ValueError("thrown")))
        self.assertEqual(log, expect)


    async def test_throw_at_a_yield_is_chained_to_the_generators_handled(
            self):
        """
        An exception thrown at a yield inside a dyn-wind, inside a try
        handling its exception, is caught in the generator with that
        exception as its context, from Koskari and from Python
        """

        caught = ("caught", "thrown", HELD)
        expect = ["in", "out", 1, "in", caught, "out", 2]

        log = []
        self.assertEqual(
            await self.mod.throw_one(self.mod.catcher_handling(log), log),
            expect)

        log = []
        gen = self.mod.catcher_handling(log)
        log.append(await gen.__anext__())
        log.append(await gen.athrow(ValueError("thrown")))
        self.assertEqual(log, expect)


    async def test_throw_through_a_wound_delegation(self):
        """
        An exception thrown at a generator delegating from inside a
        dyn-wind enters the outer extent, then the inner one, is raised
        at the inner yield, and leaves both extents on its way out, from
        Koskari and from Python
        """

        step = ["wrap-in", "in", "out", "wrap-out"]

        log = []
        self.assertEqual(
            await outcome(self.mod.throw_one(self.mod.wrapping(log), log)),
            ("raise", "ValueError", "thrown"))
        self.assertEqual(log, step + [1] + step)

        log = []
        gen = self.mod.wrapping(log)
        self.assertEqual(await gen.__anext__(), 1)
        self.assertEqual(
            await outcome(gen.athrow(KeyError("thrown"))),
            ("raise", "KeyError", "'thrown'"))
        self.assertEqual(log, step + step)
        await self.finished(gen, log)


    async def test_awaited_steps_leave_the_callers_extents_entered(self):
        """
        A Koskari caller inside its own dyn-wind and dyn-with awaits each
        step of a generator whose yields are inside a dyn-wind: the
        generator's segments run at every step, in order, and the
        caller's extents are entered once and left once
        """

        log = []
        self.assertEqual(
            await self.mod.awaits_wound(self.mod.answering(log), log),
            [
                "caller-in", ("caller", "enter"),
                "in", "out", 1,
                "in", ("got", "a"), "out", 2,
                "in", ("caught", "thrown"), "out", 3,
                "in", "out", "closed",
                ("caller", "exit", None), "caller-out",
            ])


    async def test_awaited_steps_see_the_callers_parameterize(self):
        """
        A Koskari caller awaits each step inside its own parameterize:
        the generator's outer segments read the caller's cell of that
        step, the inner ones the generator's own, and the caller reads
        its own cell after each step
        """

        log = []
        self.assertEqual(
            await self.mod.awaits_positions(self.mod.positions(log), log),
            FIRST_PARAM + [
                ("consumer", "c1"),
                ("outer-in", "c2"), ("inner-in", "gen"),
                ("inner-out", "gen"), ("outer-out", "c2"), 2,
                ("consumer", "c2"),
            ])


    async def test_value_sent_into_a_failing_re_entry_is_released(self):
        """
        A value sent at a yield whose re-entry fails in a before segment
        is never delivered, and the step lets go of it: its reference
        count is what it was before the send. The yield is past the
        body's try, so the failure reaches the step
        """

        log = []
        fail = []
        gen = self.mod.nested(log, fail)
        self.assertEqual(await gen.__anext__(), 1)
        self.assertEqual(await gen.__anext__(), 2)
        fail.append("c")
        del log[:]
        token = object()
        before = sys.getrefcount(token)
        self.assertEqual(
            await outcome(gen.asend(token)), ("raise", "ValueError", "c"))
        self.assertEqual(log, ["a-in", "b-in", "c-in", "b-out", "a-out"])
        self.assertEqual(sys.getrefcount(token), before)
        await self.finished(gen, log)


    async def test_value_held_by_a_suspended_re_entry_is_released(self):
        """
        A value sent at a yield whose before segment is suspended at
        re-entry, thrown into there: the exception is raised at the
        segment's await with no cause, the value is never delivered and
        is let go of, and the generator is done
        """

        log = []
        gate = []
        gen = self.mod.gated(log, gate)
        self.assertEqual(await gen.__anext__(), 1)
        gate.append("await")
        token = object()
        before = sys.getrefcount(token)
        step = gen.asend(token)
        self.assertEqual(step.send(None), "suspended")
        self.assertEqual(log, ["in", "out", "in"])
        with self.assertRaises(KeyError) as raised:
            step.throw(KeyError("thrown"))
        self.assertIsNone(raised.exception.__cause__)
        del step
        self.assertEqual(log, ["in", "out", "in"])
        self.assertEqual(sys.getrefcount(token), before)
        await self.finished(gen, log)


class TestWindAcrossYieldFinalizer(unittest.TestCase):
    """
    A generator dropped at a yield inside a dyn-wind is closed where it
    is dropped: the before segment runs, GeneratorExit is raised at the
    yield, and the after segment runs. No event loop is running, so no
    hook defers the close
    """

    def setUp(self):
        self.mod = asyncio.run(load())


    def test_finalizer_at_a_yield_runs_each_segment_once(self):
        log = []
        it = iter(self.mod.winder(log))
        self.assertEqual(next(it), 1)
        with Unraisables() as reports:
            del it
            gc.collect()
        self.assertEqual(log, ["in", "out", "in", "out"])
        self.assertEqual(reports.seen, [])


    def test_finalizer_at_a_yield_in_a_dyn_with(self):
        """
        A generator dropped at a yield inside a dyn-with is entered again
        and its exit is handed GeneratorExit, once
        """

        log = []
        it = iter(self.mod.recorded(log))
        self.assertEqual(next(it), 1)
        with Unraisables() as reports:
            del it
            gc.collect()
        self.assertEqual(log, RECORDED + [
            ("gen", "enter"), ("gen", "exit", "GeneratorExit")])
        self.assertEqual(reports.seen, [])


    def test_finalizer_reports_a_raising_segment(self):
        log = []
        fail = []
        it = iter(self.mod.flagged(log, fail))
        self.assertEqual(next(it), 1)
        fail.append("after")
        with Unraisables() as reports:
            del it
            gc.collect()
        self.assertEqual(log, ["in", "out", "in", "out"])
        self.assertEqual(
            [(type(e).__name__, str(e)) for e in reports.seen],
            [("ValueError", "after")])


class TestWindAcrossYieldSyncSteps(unittest.TestCase):
    """
    A send or a throw through the Python iterator over a generator
    enters the extents around its yield again before the value is
    delivered or the exception raised
    """

    def setUp(self):
        self.mod = asyncio.run(load())


    def test_send_is_delivered_after_the_before_segment(self):
        """
        A value sent through the iterator is the value of the yield
        once the before segment has run
        """

        log = []
        it = iter(self.mod.receiver(log))
        self.assertEqual(next(it), 1)
        self.assertEqual(it.send("a"), 2)
        self.assertEqual(log, ["in", "out", "in", ("got", "a"), "out"])
        with self.assertRaises(StopIteration):
            it.send("b")
        self.assertEqual(log, [
            "in", "out", "in", ("got", "a"), "out",
            "in", ("got", "b"), "out"])


    def test_throw_enters_before_it_raises(self):
        """
        An exception thrown through the iterator is raised at the yield
        once the before segment has run
        """

        log = []
        it = iter(self.mod.catcher_seen(log))
        self.assertEqual(next(it), 1)
        self.assertEqual(it.throw(ValueError("thrown")), 2)
        self.assertEqual(
            log, ["in", "out", "in", ("caught", "thrown", "None"), "out"])
        with self.assertRaises(StopIteration):
            next(it)
        self.assertEqual(log, [
            "in", "out", "in", ("caught", "thrown", "None"), "out",
            "in", "out"])


    def test_next_re_enters_nested_winders_in_order(self):
        """
        Each next() through the iterator enters the three extents
        around the yield, outermost first, and the yield or the return
        leaves them, innermost first
        """

        step = ["a-in", "b-in", "c-in", "c-out", "b-out", "a-out"]

        log = []
        it = iter(self.mod.nested(log, []))
        self.assertEqual(next(it), 1)
        self.assertEqual(log, step)
        self.assertEqual(next(it), 2)
        self.assertEqual(log, step + step)
        with self.assertRaises(StopIteration):
            next(it)
        self.assertEqual(log, step + step + step)


    def test_before_raising_at_re_entry_through_next(self):
        """
        A before segment that raises at the re-entry of next() is
        raised at the yield, here one past the body's try: the extents
        already entered are left again, the exception comes out of
        next(), and the generator is done
        """

        for which, failed in (
                ("c", ["a-in", "b-in", "c-in", "b-out", "a-out"]),
                ("b", ["a-in", "b-in", "a-out"])):
            log = []
            fail = []
            it = iter(self.mod.nested(log, fail))
            self.assertEqual(next(it), 1)
            self.assertEqual(next(it), 2)
            fail.append(which)
            del log[:]
            with self.assertRaises(ValueError) as raised:
                next(it)
            self.assertEqual(str(raised.exception), which)
            self.assertIsNone(raised.exception.__cause__)
            self.assertIsNone(raised.exception.__context__)
            self.assertEqual(log, failed)
            with self.assertRaises(StopIteration):
                next(it)
            self.assertEqual(log, failed)


class TestWindAcrossYieldDemand(unittest.TestCase):
    """
    The re-entry of a winder runs under the demand of the step that
    enters it again: a before segment that suspends at re-entry is
    refused under demand, and suspends under an async consumer. The
    before segment suspends only once the gate is set, after the first
    value
    """

    def setUp(self):
        self.mod = asyncio.run(load())


    def test_re_entry_under_demand_in_a_for_each(self):
        """
        A Koskari for-each run under demand_call steps the generator on
        a running context
        """

        log = []
        with self.assertRaises(KoskariSyncViolation) as raised:
            demand_call(self.mod.collect_gated, log, [])
        self.assertEqual(
            str(raised.exception),
            "async suspension is not allowed in demand_sync")
        self.assertEqual(log, ["in", "out", 1, "in"])


    def test_re_entry_under_a_python_step(self):
        """
        next() from Python is a demand step on the generator's own
        context, which is not running at the install
        """

        log = []
        gate = []
        it = iter(self.mod.gated(log, gate))
        self.assertEqual(next(it), 1)
        gate.append("await")
        with self.assertRaises(KoskariSyncViolation) as raised:
            next(it)
        self.assertEqual(
            str(raised.exception),
            "async suspension is not allowed in demand_sync")
        self.assertEqual(log, ["in", "out", "in"])


    def test_re_entry_under_an_async_consumer_suspends(self):
        """
        With no demand the same re-entry suspends at each step after
        the first, and the generator completes
        """

        log = []
        gate = []
        coro = consume_gated(self.mod.gated(log, gate), gate)
        suspended = []
        with self.assertRaises(StopIteration) as done:
            while True:
                suspended.append(coro.send(None))
        self.assertEqual(suspended, ["suspended", "suspended"])
        self.assertEqual(done.exception.value, [1, 2])
        self.assertEqual(log, ["in", "out", "in", "out", "in", "out"])


    def test_dyn_with_awaits_in_its_exit_and_its_enter(self):
        """
        An exit that hands back an awaitable suspends the yield's leave
        and an enter that does suspends the step's re-entry; each
        completes before the value is presented or the body goes on
        """

        log = []
        coro = drain(self.mod.managed_slow(log), log)
        suspended = []
        with self.assertRaises(StopIteration) as done:
            while True:
                suspended.append(coro.send(None))
        self.assertEqual(suspended, ["suspended"] * 6)
        self.assertIs(done.exception.value, log)
        self.assertEqual(log, [
            "enter", "entered", "exit", "exited", 1,
            "enter", "entered", "exit", "exited", 2,
            "enter", "entered", "exit", "exited", 3])


    def test_wind_out_under_a_python_step(self):
        """
        next() from Python is a demand step: the after segment a yield
        runs is refused at its await, the value is never presented, and
        the raise leaves through the generator, which is done
        """

        log = []
        it = iter(self.mod.slow_after(log))
        with self.assertRaises(KoskariSyncViolation) as raised:
            next(it)
        self.assertEqual(
            str(raised.exception),
            "async suspension is not allowed in demand_sync")
        self.assertEqual(log, ["in", "out"])
        with self.assertRaises(StopIteration):
            next(it)
        self.assertEqual(log, ["in", "out"])


# The end.
