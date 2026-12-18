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
tests.reproducers.test_demand_iter

Full-stack reproducer: demand-iter converts an iterator that can wait
into a sync iterator stepped on the demand path by every stepper, and
as a decorator makes a callable whose returned iterator is converted.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import (
    KoskariSyncViolation, demand, demand_call, demand_iter,
)
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'demand_iter.ki')


async def stream():
    yield 1
    yield 2


async def waiting_stream():
    yield 1
    await asyncio.sleep(0)
    yield 2


class TestDemandIter(unittest.IsolatedAsyncioTestCase):
    """
    demand-iter, from Python and from Koskari
    """

    async def load(self):
        mod = new_module('tests.reproducers.demand_iter')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_a_generator_is_stepped_by_python(self):
        ns = await self.load()
        view = demand_iter(ns['gen']())
        self.assertIs(iter(view), view)
        self.assertFalse(hasattr(view, '__anext__'))
        self.assertEqual(list(view), [1, 2])


    async def test_a_map_is_stepped_by_python(self):
        ns = await self.load()
        self.assertEqual(await ns['python-list'](ns['fast-map']), [2, 4, 6])


    async def test_a_waiting_map_is_refused_for_python(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            await ns['python-list'](ns['slow-map'])


    async def test_a_waiting_map_is_refused_for_koskari(self):
        ns = await self.load()
        self.assertEqual(
            await ns['collect-guarded'](await ns['slow-map']()), [2, 4, 6])
        self.assertEqual(
            await ns['converted'](ns['slow-map'], ns['collect-guarded']),
            "refused")


    async def test_a_waiting_generator_is_refused_for_koskari(self):
        ns = await self.load()
        self.assertEqual(
            await ns['collect-guarded'](demand_iter(ns['slow-gen']())),
            "refused")


    async def test_koskari_steps_what_does_not_wait(self):
        ns = await self.load()
        self.assertEqual(
            await ns['converted'](ns['fast-map'], ns['collect']), [2, 4, 6])
        self.assertEqual(
            await ns['collect'](demand_iter(ns['gen']())), [1, 2])


    async def test_a_python_async_iterator_is_converted(self):
        ns = await self.load()
        self.assertEqual(list(demand_iter(stream())), [1, 2])
        self.assertEqual(await ns['collect'](demand_iter(stream())), [1, 2])


    async def test_a_waiting_python_async_iterator_is_refused(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            list(demand_iter(waiting_stream()))
        self.assertEqual(
            await ns['collect-guarded'](demand_iter(waiting_stream())),
            "refused")


    async def test_a_sync_iterator_is_returned_as_it_is(self):
        ns = await self.load()
        plain = iter([1, 2])
        self.assertIs(demand_iter(plain), plain)
        view = demand_iter(ns['gen']())
        self.assertIs(demand_iter(view), view)
        made = ns['deco-gen']()
        self.assertIs(demand_iter(made), made)


    async def test_an_iterable_is_acquired(self):
        self.assertEqual(list(demand_iter([1, 2])), [1, 2])


    async def test_what_is_not_iterable_is_a_type_error(self):
        with self.assertRaises(TypeError):
            demand_iter(5)


    async def test_send_reaches_the_source(self):
        ns = await self.load()
        view = demand_iter(ns['echo']())
        self.assertEqual([next(view), view.send(5), view.send(6)], [0, 5, 6])
        self.assertEqual(
            await ns['send-two'](demand_iter(ns['echo']())), [0, 5, 6])


    async def test_throw_reaches_the_source(self):
        ns = await self.load()
        view = demand_iter(ns['gen']())
        next(view)
        with self.assertRaises(ValueError):
            view.throw(ValueError("thrown"))
        self.assertEqual(list(view), [])


    async def test_close_closes_the_source(self):
        ns = await self.load()
        source = ns['gen']()
        view = demand_iter(source)
        next(view)
        view.close()
        self.assertEqual(list(view), [])
        self.assertEqual(list(iter(source)), [])
        self.assertEqual(
            await ns['close-then-collect'](demand_iter(ns['gen']())), [])


    async def test_decorated_function_returns_a_converted_iterator(self):
        ns = await self.load()
        made = ns['deco-map']()
        self.assertIs(iter(made), made)
        self.assertEqual(list(made), [2, 4, 6])
        self.assertEqual(await ns['collect'](ns['deco-map']()), [2, 4, 6])
        self.assertEqual(list(ns['deco-helper']()), [1, 2])
        self.assertEqual(list((await ns['sexpr-deco']())()), [2, 3])


    async def test_decorated_function_refuses_a_wait_in_its_iterator(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            list(ns['deco-slow-map']())
        self.assertEqual(
            await ns['collect-guarded'](ns['deco-slow-map']()), "refused")


    async def test_decorated_generator_function_makes_a_generator(self):
        ns = await self.load()
        made = ns['deco-gen']()
        self.assertIs(iter(made), made)
        self.assertEqual(list(made), [1, 2])
        self.assertEqual(await ns['collect'](ns['deco-gen']()), [1, 2])


    async def test_decorated_function_passes_other_results_through(self):
        ns = await self.load()
        self.assertEqual(ns['deco-plain'](), 42)


    async def test_decorate_takes_a_callable(self):
        with self.assertRaises(TypeError):
            demand_iter(5, decorate=True)


    async def test_a_decorated_iter_dunder_serves_python_and_koskari(self):
        ns = await self.load()
        self.assertEqual(list(ns['Doubles']()), [2, 4, 6])
        self.assertEqual(await ns['collect'](ns['Doubles']()), [2, 4, 6])



class TestDemandStacking(unittest.IsolatedAsyncioTestCase):
    """
    demand and demand-iter applied over one another do not nest
    """

    async def load(self):
        mod = new_module('tests.reproducers.demand_iter')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_demand_returns_a_decorated_callable_as_it_is(self):
        ns = await self.load()
        self.assertIs(demand(ns['deco-map']), ns['deco-map'])
        self.assertIs(demand(ns['deco-gen']), ns['deco-gen'])


    async def test_decorating_twice_returns_the_first(self):
        ns = await self.load()
        self.assertIs(
            demand_iter(ns['deco-map'], decorate=True), ns['deco-map'])


    async def test_decorating_a_demand_wraps_its_function_once(self):
        ns = await self.load()
        made = demand_iter(demand(ns['fast-map']), decorate=True)
        self.assertIs(made.__wrapped__, ns['fast-map'])
        view = made()
        self.assertIs(iter(view), view)
        self.assertFalse(hasattr(view, '__anext__'))
        self.assertEqual(list(view), [2, 4, 6])


    async def test_decorating_a_demand_generator_function(self):
        ns = await self.load()
        given = demand(ns['gen'])
        made = demand_iter(given, decorate=True)
        self.assertIs(made, given)
        view = made()
        self.assertIs(iter(view), view)
        self.assertEqual(list(view), [1, 2])
        self.assertEqual(await ns['collect'](made()), [1, 2])


    async def test_converting_a_demand_iterator_returns_it(self):
        ns = await self.load()
        view = ns['deco-map']()
        self.assertIs(demand_iter(view), view)
        made = demand(ns['gen'])()
        self.assertIs(demand_iter(made), made)


    async def test_demand_call_on_a_decorated_callable_converts(self):
        ns = await self.load()
        view = demand_call(ns['deco-map'])
        self.assertIs(iter(view), view)
        self.assertFalse(hasattr(view, '__anext__'))
        self.assertEqual(list(view), [2, 4, 6])


# The end.
