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
tests.importer.test_each_close

each, list-each and dict-each hand their loop the only reference to an
iterator nothing else holds, so a comprehension left early closes it as
part of that exit: its cleanup has run when the code after the
comprehension does, with a loop running and without one. An iterator
held in a variable is left open

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import unittest

import pytest

from koskari.lib import demand_call
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_basics


SRC = """
(def gen [log]
  (try
    (begin (yield 1) (yield 2) (yield 3))
    (finally: (log.append "finally"))))

(def break_each [log]
  (for-each [x (each [y (gen log)] y)] (break))
  (log.append "after loop")
  log)

(def break_each_filtered [log]
  (for-each [x (each [y (gen log)] when: (> y 1) y)] (break))
  (log.append "after loop")
  log)

(def each_held [log]
  (var g (gen log))
  (for-each [x (each [y g] y)] (break))
  (log.append "after loop")
  g)

(def list_raises [log]
  (list-each [x (gen log)]
    (if (== x 2) (raise (KeyError "body")) x)))

(def list_filtered_raises [log]
  (list-each [x (gen log)] when: (> x 0)
    (if (== x 2) (raise (KeyError "body")) x)))

(def dict_raises [log]
  (dict-each [x (gen log)]
    key: (if (== x 2) (raise (KeyError "body")) x)
    value: x))

(def dict_pairs_raises [log]
  (dict-each [x (gen log)]
    (if (== x 2) (raise (KeyError "body")) #(x x))))

(def list_held [log]
  (var g (gen log))
  (try
    (list-each [x g] (raise (KeyError "body")))
    ([e KeyError] None))
  (log.append "after")
  g)

(def list_whole [log]
  (list-each [x (gen log)] (* x 2)))

(def dict_whole [log]
  (dict-each [x (gen log)] key: x value: (* x 2)))
"""


async def load():
    mod = new_module("each_close")
    vars(mod)["__file__"] = "<each_close>"
    await load_module_source_async(mod, SRC)
    return vars(mod)


class TestEachCloseUnderALoop(unittest.IsolatedAsyncioTestCase):
    """
    A comprehension left early closes an iterator it holds alone, with
    an event loop running
    """

    async def asyncSetUp(self):
        self.mod = await load()

    async def test_break_out_of_each_closes_its_source(self):
        self.assertEqual(await self.mod["break_each"]([]),
                         ["finally", "after loop"])

    async def test_break_out_of_a_filtered_each_closes_its_source(self):
        self.assertEqual(await self.mod["break_each_filtered"]([]),
                         ["finally", "after loop"])

    async def test_each_over_a_held_iterator_leaves_it_open(self):
        log = []
        g = await self.mod["each_held"](log)
        self.assertEqual(log, ["after loop"])
        self.assertEqual(await g.__anext__(), 2)

    async def test_list_each_closes_its_source_when_the_body_raises(self):
        log = []
        with self.assertRaises(KeyError):
            await self.mod["list_raises"](log)
        self.assertEqual(log, ["finally"])

    async def test_filtered_list_each_closes_its_source(self):
        log = []
        with self.assertRaises(KeyError):
            await self.mod["list_filtered_raises"](log)
        self.assertEqual(log, ["finally"])

    async def test_dict_each_closes_its_source_when_the_key_raises(self):
        log = []
        with self.assertRaises(KeyError):
            await self.mod["dict_raises"](log)
        self.assertEqual(log, ["finally"])

    async def test_dict_each_closes_its_source_when_the_body_raises(self):
        log = []
        with self.assertRaises(KeyError):
            await self.mod["dict_pairs_raises"](log)
        self.assertEqual(log, ["finally"])

    async def test_list_each_over_a_held_iterator_leaves_it_open(self):
        log = []
        g = await self.mod["list_held"](log)
        self.assertEqual(log, ["after"])
        self.assertEqual(await g.__anext__(), 2)

    async def test_comprehensions_run_to_the_end(self):
        log = []
        self.assertEqual(await self.mod["list_whole"](log), [2, 4, 6])
        self.assertEqual(await self.mod["dict_whole"](log),
                         {1: 2, 2: 4, 3: 6})
        self.assertEqual(log, ["finally", "finally"])


class TestEachCloseWithNoLoop(unittest.TestCase):
    """
    The same when Python calls the function synchronously, with no
    event loop running
    """

    @classmethod
    def setUpClass(cls):
        cls.mod = asyncio.run(load())

    def test_break_out_of_each_closes_its_source(self):
        self.assertEqual(demand_call(self.mod["break_each"], []),
                         ["finally", "after loop"])

    def test_list_each_closes_its_source_when_the_body_raises(self):
        log = []
        with self.assertRaises(KeyError):
            demand_call(self.mod["list_raises"], log)
        self.assertEqual(log, ["finally"])

    def test_dict_each_closes_its_source_when_the_key_raises(self):
        log = []
        with self.assertRaises(KeyError):
            demand_call(self.mod["dict_raises"], log)
        self.assertEqual(log, ["finally"])


# The end.
