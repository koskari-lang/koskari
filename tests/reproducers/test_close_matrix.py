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
tests.reproducers.test_close_matrix

How a generator ends, over every combination of five choices: how it is
stepped, what ends it, what it delegates to, whether its yield is inside
a dyn-wind, and what its cleanup does. Each cell is run at the
generator's first yield and asserts the cleanup that ran, in order, what
the caller got, what was reported, and that no generator is left
mid-step.

What a cell expects is computed by expect() from the rules the user
documentation states, never taken from a run. The cells CPython has a
shape for, a sync generator delegating with yield from, are also run as
that Python generator, which must agree with the same rules

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import collections
import gc
import inspect
import itertools
import sys
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(def leaf [log act]
  (try
    (begin (yield 1) (yield 2))
    (finally:
      (log.append "leaf start")
      (act)
      (log.append "leaf end"))))


(def leaf_wound [log act]
  (dyn-wind
    (before: (log.append "in"))
    (body:
      (try
        (begin (yield 1) (yield 2))
        (finally:
          (log.append "leaf start")
          (act)
          (log.append "leaf end"))))
    (after: (log.append "out"))))


(def plain [delegate log]
  (try
    (yield-from delegate)
    (finally: (log.append "outer finally"))))


(def wound [delegate log]
  (try
    (dyn-wind
      (before: (log.append "in"))
      (body: (yield-from delegate))
      (after: (log.append "out")))
    (finally: (log.append "outer finally"))))


(def plain_map [source log]
  (try
    (yield-from (map same source))
    (finally: (log.append "outer finally"))))


(def wound_map [source log]
  (try
    (dyn-wind
      (before: (log.append "in"))
      (body: (yield-from (map same source)))
      (after: (log.append "out")))
    (finally: (log.append "outer finally"))))
"""


REFUSED = "async suspension is not allowed in demand"
IGNORED = "async generator ignored GeneratorExit"

STEPPINGS = ("sync", "async")
ENDINGS = ("close", "throw", "drop")
DELEGATES = ("none", "koskari", "pygen", "pyasync", "iterator", "map")
WINDERS = (False, True)
CLEANUPS = ("completes", "raises", "awaits")

Cell = collections.namedtuple(
    "Cell", ("stepping", "ending", "delegate", "winder", "cleanup"))

CELLS = [Cell(*parts) for parts in itertools.product(
    STEPPINGS, ENDINGS, DELEGATES, WINDERS, CLEANUPS)]


def skip_reason(cell):
    """
    Why a cell cannot be run, or None for one that can

    :param cell: the Cell
    :return: the reason, or None
    """

    if cell.delegate == "pyasync" and cell.stepping == "sync":
        return "a Python async generator is stepped only by awaiting"
    if cell.delegate == "pygen" and cell.cleanup == "awaits":
        return "a Python generator's cleanup cannot await"
    if cell.delegate == "iterator" and cell.cleanup != "completes":
        return "a plain iterator has no cleanup"
    if cell.delegate == "map" and cell.cleanup != "completes":
        return "closing a map closes no source, so no cleanup runs"
    return None


def refused(cell):
    """
    Whether the cell's cleanup awaits where nothing can be awaited: a
    step made through the sync iterator, or a drop with no loop

    :param cell: the Cell
    :return: True when the await is refused
    """

    return cell.cleanup == "awaits" and cell.stepping == "sync"


def expect(cell):
    """
    What the cell's ending does, from the documented rules. Cleanup
    runs innermost first: the delegate's or the generator's own finally,
    then the dyn-wind's after segment, then the delegating generator's
    finally. A dyn-wind around the yield is entered again before the
    ending is raised at the yield. A cleanup that raises replaces the
    ending's exception. An await in cleanup completes under a loop, and
    where nothing can be awaited it is refused at the await: the caller
    of a close or a throw gets the refusal, and a drop reports the close
    as ignored. A close that completes returns None, a throw that
    nothing catches comes back, and a drop reports only a failure

    :param cell: the Cell
    :return: the log, the caller's outcome or None for a drop, and the
      reports, each a pair of type name and message
    """

    log = []
    if cell.winder:
        log.append("in")
    if cell.delegate in ("none", "koskari", "pygen", "pyasync"):
        log.append("leaf start")
        if cell.cleanup == "completes" or (
                cell.cleanup == "awaits" and not refused(cell)):
            log.append("leaf end")
    if cell.winder:
        log.append("out")
    if cell.delegate != "none":
        log.append("outer finally")

    failure = None
    if cell.cleanup == "raises":
        failure = ("RuntimeError", "cleanup")
    elif refused(cell):
        failure = ("KoskariSyncViolation", REFUSED)

    if cell.ending == "drop":
        if failure is None:
            return log, None, []
        if refused(cell):
            return log, None, [("RuntimeError", IGNORED)]
        return log, None, [failure]

    if failure is not None:
        return log, ("raise",) + failure, []
    if cell.ending == "close":
        return log, ("value", None), []
    return log, ("raise", "ValueError", "thrown"), []


def act_completes():
    return None


def act_raises():
    raise RuntimeError("cleanup")


def act_awaits():
    return asyncio.sleep(0)


ACTS = {
    "completes": act_completes,
    "raises": act_raises,
    "awaits": act_awaits,
}


def same(value):
    return value


def py_leaf(log, act):
    """
    The Python generator with the leaf's cleanup
    """

    try:
        yield 1
        yield 2
    finally:
        log.append("leaf start")
        act()
        log.append("leaf end")


async def py_aleaf(log, act):
    """
    The Python async generator with the leaf's cleanup
    """

    try:
        yield 1
        yield 2
    finally:
        log.append("leaf start")
        result = act()
        if inspect.isawaitable(result):
            await result
        log.append("leaf end")


def py_plain(delegate, log):
    """
    The Python generator that delegates as plain does
    """

    try:
        yield from delegate
    finally:
        log.append("outer finally")


async def load():
    """
    The module of generators under test, with its Python helper
    """

    module = new_module("close_matrix")
    vars(module)["__file__"] = "<close_matrix>"
    vars(module).update(same=same)
    await load_module_source_async(module, SRC)
    return module


def build(mod, cell, log):
    """
    The generator the cell ends, with what it delegates to

    :param mod: the loaded module
    :param cell: the Cell
    :param log: the list every cleanup appends to
    :return: the generator, its delegate or None, and the source of a
      map delegate or None
    """

    act = ACTS[cell.cleanup]

    if cell.delegate == "none":
        made = mod.leaf_wound if cell.winder else mod.leaf
        return made(log, act), None, None

    if cell.delegate == "map":
        source = mod.leaf(log, act)
        made = mod.wound_map if cell.winder else mod.plain_map
        return made(source, log), None, source

    if cell.delegate == "koskari":
        delegate = mod.leaf(log, act)
    elif cell.delegate == "pygen":
        delegate = py_leaf(log, act)
    elif cell.delegate == "pyasync":
        delegate = py_aleaf(log, act)
    else:
        delegate = iter([1, 2])

    made = mod.wound if cell.winder else mod.plain
    return made(delegate, log), delegate, None


def build_twin(cell, log):
    """
    The Python generator of the cell's shape, for a cell CPython has
    one for

    :param cell: the Cell
    :param log: the list every cleanup appends to
    :return: the generator, and the source of a map delegate or None
    """

    act = ACTS[cell.cleanup]

    if cell.delegate == "none":
        return py_leaf(log, act), None
    if cell.delegate == "iterator":
        return py_plain(iter([1, 2]), log), None
    if cell.delegate == "map":
        source = py_leaf(log, act)
        return py_plain(map(same, source), log), source
    return py_plain(py_leaf(log, act), log), None


def has_twin(cell):
    """
    Whether CPython has the cell's shape: a sync step, no dyn-wind, a
    delegate a Python generator can stand for, and no await
    """

    return (cell.stepping == "sync" and not cell.winder
            and cell.delegate in (
                "none", "koskari", "pygen", "iterator", "map")
            and cell.cleanup != "awaits")


def outcome_of(call):
    """
    Collapse a call into a comparable tuple
    """

    try:
        return ("value", call())
    except BaseException as exc:
        return ("raise", type(exc).__name__, str(exc))


async def outcome_of_await(awaitable):
    """
    Collapse an await into a comparable tuple
    """

    try:
        return ("value", await awaitable)
    except BaseException as exc:
        return ("raise", type(exc).__name__, str(exc))


class Reports:
    """
    Collects what is reported for the extent of a block: the exceptions
    given to sys.unraisablehook, and those given to a loop's exception
    handler when a loop is passed
    """

    def __init__(self, loop=None):
        self.loop = loop
        self.seen = []


    def add(self, exc):
        if exc is not None:
            self.seen.append((type(exc).__name__, str(exc)))


    def __enter__(self):
        gc.collect()
        self.prior = sys.unraisablehook
        sys.unraisablehook = lambda unraisable: self.add(unraisable.exc_value)
        if self.loop is not None:
            self.prior_handler = self.loop.get_exception_handler()
            self.loop.set_exception_handler(
                lambda loop, context: self.add(context.get("exception")))
        return self


    def __exit__(self, *exc):
        sys.unraisablehook = self.prior
        if self.loop is not None:
            self.loop.set_exception_handler(self.prior_handler)
        return False


def end_sync(cell, holder):
    """
    Step a generator to its first yield through the sync iterator, end
    it as the cell says, and step it again

    :param cell: the Cell
    :param holder: a list of the generator alone, taken out of it here
      so that a drop lets go of the last reference
    :return: the first value, the caller's outcome or None for a drop,
      the reports, and the outcome of the step after the ending or None
      for a drop
    """

    it = iter(holder.pop())
    first = next(it)
    after = None

    with Reports() as reports:
        if cell.ending == "close":
            outcome = outcome_of(it.close)
        elif cell.ending == "throw":
            outcome = outcome_of(lambda: it.throw(ValueError("thrown")))
        else:
            outcome = None
            del it
            gc.collect()

    if cell.ending != "drop":
        after = outcome_of(lambda: next(it))
    return first, outcome, reports.seen, after


def setUpModule():
    """
    Set aside every object alive before the cells run. Each cell forces
    full collections, and a full collection scans the whole heap, which
    late in a suite run is large; a frozen object is skipped
    """

    gc.collect()
    gc.freeze()


def tearDownModule():
    """
    Put the objects set aside back under collection
    """

    gc.unfreeze()


class TestCloseMatrixRules(unittest.TestCase):
    """
    The rule set against itself and against CPython
    """

    def test_every_cell_is_run_or_has_a_reason(self):
        run = [cell for cell in CELLS if skip_reason(cell) is None]
        self.assertEqual(len(CELLS), 216)
        self.assertEqual(len(run), 138)


    def test_rules_agree_with_cpython(self):
        for cell in CELLS:
            if skip_reason(cell) is not None or not has_twin(cell):
                continue
            with self.subTest(cell=cell):
                log = []
                twin, source = build_twin(cell, log)
                holder = [twin]
                del twin
                first, outcome, reports, after = end_sync(cell, holder)
                self.assertEqual(first, 1)
                self.assertEqual(
                    (log, outcome, reports), expect(cell))
                if cell.ending != "drop":
                    self.assertEqual(after, ("raise", "StopIteration", ""))
                if source is not None:
                    self.assertEqual(next(source), 2)
                    source.close()


class TestCloseMatrixSync(unittest.TestCase):
    """
    The cells stepped through the sync iterator, with no loop running
    """

    @classmethod
    def setUpClass(cls):
        cls.mod = asyncio.run(load())


    def test_cells(self):
        for cell in CELLS:
            if cell.stepping != "sync" or skip_reason(cell) is not None:
                continue
            with self.subTest(cell=cell):
                self.run_cell(cell)


    def run_cell(self, cell):
        log = []
        subject, delegate, source = build(self.mod, cell, log)
        holder = [subject]
        del subject
        first, outcome, reports, after = end_sync(cell, holder)

        self.assertEqual(first, 1)
        if cell.winder:
            self.assertEqual(log[:2], ["in", "out"])
            del log[:2]
        self.assertEqual((log, outcome, reports), expect(cell))

        done = ("raise", "StopIteration", "")
        if cell.ending != "drop":
            self.assertEqual(after, done)
        if cell.delegate == "koskari":
            self.assertEqual(outcome_of(lambda: next(iter(delegate))), done)
        elif cell.delegate == "pygen":
            self.assertEqual(outcome_of(lambda: next(delegate)), done)
        elif cell.delegate == "map":
            held = iter(source)
            self.assertEqual(next(held), 2)
            held.close()


class TestCloseMatrixAsync(unittest.IsolatedAsyncioTestCase):
    """
    The cells stepped by awaiting, under a running loop
    """

    async def asyncSetUp(self):
        self.mod = await load()


    async def test_cells(self):
        for cell in CELLS:
            if cell.stepping != "async" or skip_reason(cell) is not None:
                continue
            with self.subTest(cell=cell):
                await self.run_cell(cell)


    async def run_cell(self, cell):
        log = []
        subject, delegate, source = build(self.mod, cell, log)
        first = await subject.__anext__()
        after = None

        with Reports(asyncio.get_running_loop()) as reports:
            if cell.ending == "close":
                outcome = await outcome_of_await(subject.aclose())
            elif cell.ending == "throw":
                outcome = await outcome_of_await(
                    subject.athrow(ValueError("thrown")))
            else:
                outcome = None
                del subject
                for _ in range(4):
                    gc.collect()
                    await asyncio.sleep(0)
                gc.collect()

        if cell.ending != "drop":
            after = await outcome_of_await(subject.__anext__())
            del subject

        self.assertEqual(first, 1)
        if cell.winder:
            self.assertEqual(log[:2], ["in", "out"])
            del log[:2]
        self.assertEqual((log, outcome, reports.seen), expect(cell))

        done = ("raise", "StopAsyncIteration", "")
        if cell.ending != "drop":
            self.assertEqual(after, done)
        if cell.delegate in ("koskari", "pyasync"):
            self.assertEqual(
                await outcome_of_await(delegate.__anext__()), done)
        elif cell.delegate == "pygen":
            self.assertEqual(
                outcome_of(lambda: next(delegate)),
                ("raise", "StopIteration", ""))
        elif cell.delegate == "map":
            self.assertEqual(await source.__anext__(), 2)
            await source.aclose()


# The end.
