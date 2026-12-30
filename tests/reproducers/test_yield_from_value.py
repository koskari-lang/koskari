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
tests.reproducers.test_yield_from_value

The value of a yield-from: the delegate's return value, as Python's
yield from evaluates to it. Each sync case is also run as the Python
generator of the same shape, which must give the same elements, the
same value of the delegation and the same return value

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import sys
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(def inner []
  (yield 1)
  (yield 2)
  (return "done"))


(def silent []
  (yield 1)
  (yield 2)
  (return None))


(def catcher []
  (try
    (begin (yield 1) (yield 2))
    ([ValueError as: e] (return "caught"))))


(def echo []
  (var got (yield 1))
  (return got))


(class Tally []
  (def __init__ [self]
    (set-attr self count 0))

  (def __iter__ [self]
    self)

  (def __next__ [self]
    (set-attr self count (+ self.count 1))
    (when (> self.count 2)
      (raise (StopIteration "tallied")))
    self.count))


(def outer [delegate box]
  (box.append (yield-from delegate))
  (return "outer"))


(def forward [delegate]
  (yield-from delegate))


(def statement [delegate]
  (yield-from delegate)
  (yield "after"))


(def opt_out [delegate]
  (yield-from delegate)
  (return None))
"""


def py_inner():
    yield 1
    yield 2
    return "done"


def py_silent():
    yield 1
    yield 2


def py_catcher():
    try:
        yield 1
        yield 2
    except ValueError:
        return "caught"


def py_echo():
    got = yield 1
    return got


async def py_async_inner():
    yield 1
    yield 2


class Counted:
    """
    A plain iterator that ends by raising StopIteration with a value
    """

    def __init__(self, value="counted"):
        self.count = 0
        self.value = value


    def __iter__(self):
        return self


    def __next__(self):
        self.count += 1
        if self.count > 2:
            raise StopIteration(self.value)
        return self.count


class Reassigned:
    """
    A plain iterator that ends by raising a StopIteration whose value
    was reassigned after it was made
    """

    def __init__(self):
        self.count = 0


    def __iter__(self):
        return self


    def __next__(self):
        self.count += 1
        if self.count > 2:
            stop = StopIteration("pizza")
            stop.value = "beer"
            raise stop
        return self.count


class Echoer:
    """
    An iterator with a send method and no generator behind it, which
    ends at its first send by raising StopIteration with the value sent
    """

    def __iter__(self):
        return self


    def __next__(self):
        return 1


    def send(self, value):
        raise StopIteration(value)


def py_outer(delegate, box):
    """
    The Python generator that delegates as outer does
    """

    box.append((yield from delegate))
    return "outer"


def drain(it):
    """
    Step a sync iterator to its end

    :param it: the iterator
    :return: the elements, and the StopIteration value
    """

    seen = []
    while True:
        try:
            seen.append(next(it))
        except StopIteration as stop:
            return seen, stop.value


async def load():
    """
    The module of generators under test
    """

    module = new_module("yield_from_value")
    vars(module)["__file__"] = "<yield_from_value>"
    await load_module_source_async(module, SRC)
    return module


class TestYieldFromValueSync(unittest.TestCase):
    """
    The delegation stepped through the sync iterator, beside its Python
    twin
    """

    @classmethod
    def setUpClass(cls):
        cls.mod = asyncio.run(load())


    def both(self, delegate, twin_delegate):
        """
        The Koskari outer over delegate and the Python outer over
        twin_delegate, each with the box its delegation's value goes to

        :return: two pairs of iterator and box
        """

        box = []
        twin_box = []
        return ((iter(self.mod.outer(delegate, box)), box),
                (py_outer(twin_delegate, twin_box), twin_box))


    def test_value_is_the_delegates_return_value(self):
        mod = self.mod
        cases = {
            "koskari": (mod.inner, py_inner, "done"),
            "koskari returning None": (mod.silent, py_silent, None),
            "python generator": (py_inner, py_inner, "done"),
            "python generator ending": (py_silent, py_silent, None),
            "iterator raising a value": (Counted, Counted, "counted"),
            "koskari class raising a value": (
                mod.Tally, lambda: Counted("tallied"), "tallied"),
            "iterator": (lambda: iter([1, 2]), lambda: iter([1, 2]), None),
        }

        for name, (make, make_twin, value) in cases.items():
            with self.subTest(delegate=name):
                for it, box in self.both(make(), make_twin()):
                    self.assertEqual(drain(it), ([1, 2], "outer"))
                    self.assertEqual(box, [value])


    @unittest.skipIf(
        sys.version_info < (3, 13),
        "before 3.13 CPython's own fetch reads the value")
    def test_value_is_the_stop_iterations_value_attribute(self):
        for it, box in self.both(Reassigned(), Reassigned()):
            self.assertEqual(drain(it), ([1, 2], "outer"))
            self.assertEqual(box, ["beer"])


    def test_value_after_a_caught_throw(self):
        mod = self.mod
        cases = {
            "koskari": (mod.catcher, py_catcher),
            "python generator": (py_catcher, py_catcher),
        }

        for name, (make, make_twin) in cases.items():
            with self.subTest(delegate=name):
                for it, box in self.both(make(), make_twin()):
                    self.assertEqual(next(it), 1)
                    with self.assertRaises(StopIteration) as raised:
                        it.throw(ValueError("thrown"))
                    self.assertEqual(raised.exception.value, "outer")
                    self.assertEqual(box, ["caught"])


    def test_value_after_a_send(self):
        mod = self.mod
        cases = {
            "koskari": (mod.echo, py_echo),
            "python generator": (py_echo, py_echo),
            "class with a send method": (Echoer, Echoer),
        }

        for name, (make, make_twin) in cases.items():
            with self.subTest(delegate=name):
                for it, box in self.both(make(), make_twin()):
                    self.assertEqual(next(it), 1)
                    with self.assertRaises(StopIteration) as raised:
                        it.send("sent")
                    self.assertEqual(raised.exception.value, "outer")
                    self.assertEqual(box, ["sent"])


    def test_last_form_returns_the_delegates_return_value(self):
        mod = self.mod
        for name, make in (("koskari", mod.inner), ("python", py_inner)):
            with self.subTest(delegate=name):
                it = iter(mod.forward(make()))
                self.assertEqual(drain(it), ([1, 2], "done"))


    def test_return_none_after_it_returns_nothing(self):
        it = iter(self.mod.opt_out(self.mod.inner()))
        self.assertEqual(drain(it), ([1, 2], None))


    def test_statement_position_leaves_nothing_behind(self):
        it = iter(self.mod.statement(self.mod.inner()))
        self.assertEqual(drain(it), ([1, 2, "after"], None))


class TestYieldFromValueAsync(unittest.IsolatedAsyncioTestCase):
    """
    The delegation stepped by awaiting, under a running loop
    """

    async def asyncSetUp(self):
        self.mod = await load()


    async def run_outer(self, delegate):
        """
        Step outer over delegate to its end

        :return: the elements, and the box its delegation's value went
          to
        """

        box = []
        seen = []
        async for element in self.mod.outer(delegate, box):
            seen.append(element)
        return seen, box


    async def test_koskari_generator(self):
        seen, box = await self.run_outer(self.mod.inner())
        self.assertEqual((seen, box), ([1, 2], ["done"]))


    async def test_python_generator(self):
        seen, box = await self.run_outer(py_inner())
        self.assertEqual((seen, box), ([1, 2], ["done"]))


    async def test_python_async_generator_has_no_return_value(self):
        seen, box = await self.run_outer(py_async_inner())
        self.assertEqual((seen, box), ([1, 2], [None]))


    async def test_last_form_reaches_the_python_consumer(self):
        gen = self.mod.forward(self.mod.inner())
        self.assertEqual(await gen.__anext__(), 1)
        self.assertEqual(await gen.__anext__(), 2)
        with self.assertRaises(StopAsyncIteration) as raised:
            await gen.__anext__()
        self.assertEqual(raised.exception.args, ("done",))


# The end.
