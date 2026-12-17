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
tests.reproducers.test_param_python_steps

A step made from Python reads the parameterize bindings of the code
making it, as a step made from Koskari does, for every iterator that
keeps a context between steps

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import unittest

import pytest

from koskari.lib import demand, demand_call
from koskari.module import load_module_source_async, new_module
from koskari.types import parameterize


pytestmark = pytest.mark.phase_reproducers


SRC = """
(define-parameter p "root")
(define-parameter q 0)

def reads []:
    while True:
        (yield p)

var demand-reads (demand reads)

def mapped []:
    (map (lambda [x] p) (range 9))

def own-binding []:
    parameterize [[q 1]]:
        (yield p)
        (yield p)
    (yield p)

def rebinds []:
    (yield p)
    parameterize [[p "own"]]:
        (yield p)
        (yield p)
    (yield p)

def waits [event]:
    while True:
        (await (event.wait))
        (yield p)

def reads-sent []:
    while True:
        try:
            (yield p)
        except [ValueError]:
            (yield (+ "caught " p))

def cleanup [log]:
    try:
        while True:
            (yield p)
    finally:
        (log.append p)

@demand
def p-set [value]:
    (define-parameter p)
    (set! p value)

def step-under [it value]:
    parameterize [[p value]]:
        (iter-next it)
"""


def under(value, call, *args):
    with parameterize(p=value):
        return call(*args)


class TestParamPythonSteps(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        module = new_module("param_python_steps")
        vars(module)["__file__"] = "<param_python_steps>"
        await load_module_source_async(module, SRC)
        return vars(module)


    async def test_every_sync_step_reads_its_own_binding(self):
        ns = await self.load()
        made = {
            "demand generator": ns["demand-reads"](),
            "iter of a generator": iter(ns["reads"]()),
            "iter of a map": iter(demand_call(ns["mapped"])),
        }
        for name, it in made.items():
            with self.subTest(name=name):
                self.assertEqual(under("a", next, it), "a")
                self.assertEqual(under("b", next, it), "b")
                self.assertEqual(next(it), "root")
                self.assertEqual(
                    demand_call(ns["step-under"], it, "k"), "k")
                self.assertEqual(next(it), "root")


    async def test_every_async_step_of_a_map_reads_its_own_binding(self):
        ns = await self.load()
        it = demand_call(ns["mapped"]).__aiter__()
        with parameterize(p="a"):
            self.assertEqual(await it.__anext__(), "a")
        with parameterize(p="b"):
            self.assertEqual(await it.__anext__(), "b")
        self.assertEqual(await it.__anext__(), "root")


    async def test_a_binding_of_the_generator_covers_the_stepper(self):
        ns = await self.load()
        it = iter(ns["rebinds"]())
        self.assertEqual(under("a", next, it), "a")
        self.assertEqual(under("b", next, it), "own")
        self.assertEqual(under("c", next, it), "own")
        self.assertEqual(under("d", next, it), "d")


    async def test_another_binding_of_the_generator_hides_nothing(self):
        ns = await self.load()
        it = iter(ns["own-binding"]())
        self.assertEqual(under("a", next, it), "a")
        self.assertEqual(under("b", next, it), "b")
        self.assertEqual(next(it), "root")


    async def test_steps_under_one_binding_follow_its_changes(self):
        ns = await self.load()
        it = iter(ns["rebinds"]())
        g = ns["demand-reads"]()
        with parameterize(p="a"):
            self.assertEqual([next(it), next(it), next(it)],
                             ["a", "own", "own"])
            self.assertEqual([next(g), next(g)], ["a", "a"])
            with parameterize(p="b"):
                self.assertEqual(next(g), "b")
            self.assertEqual(next(g), "a")
            ns["p-set"]("c")
            self.assertEqual([next(it), next(g)], ["c", "c"])
        self.assertEqual(next(g), "root")


    async def test_send_and_throw_are_steps(self):
        ns = await self.load()
        g = ns["demand-reads"]()
        self.assertEqual(under("a", next, g), "a")
        self.assertEqual(under("b", g.send, None), "b")

        g = demand(ns["reads-sent"])()
        self.assertEqual(under("a", next, g), "a")
        self.assertEqual(under("b", g.throw, ValueError()), "caught b")


    async def test_a_step_keeps_its_binding_while_it_waits(self):
        ns = await self.load()
        event = asyncio.Event()
        g = ns["waits"](event)

        async def step():
            with parameterize(p="a"):
                return await g.__anext__()

        task = asyncio.ensure_future(step())
        await asyncio.sleep(0)
        with parameterize(p="b"):
            event.set()
            self.assertEqual(await task, "a")
            self.assertEqual(await g.__anext__(), "b")
        self.assertEqual(await g.__anext__(), "root")
        await g.aclose()


    async def test_a_close_reads_the_bindings_where_it_is_made(self):
        ns = await self.load()
        log = []

        g = demand(ns["cleanup"])(log)
        self.assertEqual(under("a", next, g), "a")
        under("b", g.close)
        self.assertEqual(log, ["b"])

        g = ns["cleanup"](log)
        with parameterize(p="a"):
            self.assertEqual(await g.__anext__(), "a")
        with parameterize(p="c"):
            await g.aclose()
        self.assertEqual(log, ["b", "c"])


    async def test_the_stepper_keeps_its_own_bindings(self):
        ns = await self.load()
        it = iter(ns["rebinds"]())
        with parameterize(p="a"):
            next(it)
            next(it)
            self.assertEqual(demand_call(ns["step-under"],
                                         ns["demand-reads"](), "k"), "k")
            self.assertEqual(next(ns["demand-reads"]()), "a")


# The end.
