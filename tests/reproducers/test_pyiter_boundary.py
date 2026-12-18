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
tests.reproducers.test_pyiter_boundary

A generator's iterator stepped from Python

next(it) and it.__next__() are one step, and it.send, it.throw and
it.close answer as that step does: the same elements, the same end,
and the same refusals.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'pyiter_boundary.ki')


def by_slot(it):
    return next(it)


def by_method(it):
    return it.__next__()


def by_send(it):
    return it.send(None)


_STEPS = (('next', by_slot), ('__next__', by_method), ('send', by_send))


class TestPyIterBoundary(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('tests.reproducers.pyiter_boundary')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_elements_and_the_return_value(self):
        ns = await self.load()
        for name, step in _STEPS:
            with self.subTest(step=name):
                it = iter(ns['returner']())
                self.assertEqual(step(it), 1)
                with self.assertRaises(StopIteration) as stop:
                    step(it)
                self.assertEqual(stop.exception.value, 9)
                with self.assertRaises(StopIteration) as stop:
                    step(it)
                self.assertIsNone(stop.exception.value)


    async def test_a_body_that_awaits_is_refused(self):
        ns = await self.load()
        for name, step in _STEPS:
            with self.subTest(step=name):
                it = iter(ns['sleepy']())
                with self.assertRaises(KoskariSyncViolation):
                    step(it)


    async def test_an_awaitable_element_is_returned_as_it_is(self):
        ns = await self.load()
        for name, step in _STEPS:
            with self.subTest(step=name):
                fut = asyncio.get_running_loop().create_future()
                it = iter(ns['handing'](fut))
                self.assertIs(step(it), fut)
                fut.cancel()


    async def test_a_body_stepping_itself_is_refused(self):
        ns = await self.load()
        for name, step in _STEPS:
            with self.subTest(step=name):
                box = [None]
                it = iter(ns['stepping-itself'](box))
                box[0] = it
                self.assertEqual(step(it), 1)
                self.assertEqual(step(it), 2)
                self.assertEqual(
                    box[1:], ["ValueError('generator already executing')"])


    async def test_a_body_closing_itself_is_refused(self):
        ns = await self.load()
        for name, step in _STEPS:
            with self.subTest(step=name):
                box = [None]
                it = iter(ns['closing-itself'](box))
                box[0] = it
                self.assertEqual(step(it), 1)
                self.assertEqual(step(it), 2)
                self.assertEqual(
                    box[1:], ["ValueError('generator already executing')"])


    async def test_send_delivers_the_value(self):
        ns = await self.load()
        it = iter(ns['echo']())
        self.assertEqual(next(it), 0)
        self.assertEqual(it.send(5), 5)
        self.assertEqual(next(it), None)


    async def test_throw_is_raised_at_the_yield(self):
        ns = await self.load()
        it = iter(ns['catcher']())
        self.assertEqual(next(it), 1)
        self.assertEqual(it.throw(ValueError("boom")), "caught")
        with self.assertRaisesRegex(KeyError, "late"):
            it.throw(KeyError("late"))
        with self.assertRaisesRegex(KeyError, "later"):
            it.throw(KeyError("later"))


    async def test_close_runs_the_cleanup(self):
        ns = await self.load()
        log = []
        it = iter(ns['cleanup'](log))
        self.assertEqual(next(it), 1)
        self.assertIsNone(it.close())
        self.assertEqual(log, ["cleaned"])
        self.assertIsNone(it.close())
        for name, step in _STEPS:
            with self.subTest(step=name):
                with self.assertRaises(StopIteration):
                    step(it)


    async def test_close_refuses_a_yield(self):
        ns = await self.load()
        it = iter(ns['stubborn']())
        self.assertEqual(next(it), 1)
        with self.assertRaisesRegex(
                RuntimeError, "generator ignored GeneratorExit"):
            it.close()
        with self.assertRaises(StopIteration):
            next(it)


    async def test_close_refuses_a_cleanup_that_awaits(self):
        ns = await self.load()
        log = []
        it = iter(ns['sleepy-cleanup'](log))
        self.assertEqual(next(it), 1)
        with self.assertRaises(KoskariSyncViolation):
            it.close()
        self.assertEqual(log, [])


    async def test_close_of_an_iterator_not_started(self):
        ns = await self.load()
        log = []
        it = iter(ns['cleanup'](log))
        self.assertIsNone(it.close())
        self.assertEqual(log, [])
        with self.assertRaises(StopIteration):
            next(it)


# The end.
