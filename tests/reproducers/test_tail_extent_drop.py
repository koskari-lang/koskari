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
tests.reproducers.test_tail_extent_drop

Full-stack reproducer: a promoted tail call from inside a let binding
must uninstall the discardable NS extent at the frame handoff instead
of stranding one node per iteration on the dynamic chain until the
final return

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import traceback
import unittest

import pytest

from koskari.lib import (
    demand, demand_call, get_frame_depth_limit, partial,
    set_frame_depth_limit)
from koskari.module import init_module, load_module_async, new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'tail_extent_drop.ki')


class TestTailExtentDrop(unittest.IsolatedAsyncioTestCase):
    """
    Promoted tail calls through let uninstall the NS extent per hop
    """

    async def load_module(self):
        mod = new_module('tests.reproducers.tail_extent_drop')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return mod


    async def test_deep_tail_loop_through_let_completes(self):
        mod = await self.load_module()
        result = await mod.quiet_loop(200000)
        self.assertEqual(result, 0)


    async def test_chain_holds_one_frame_after_many_hops(self):
        # each promoted hop opens a fresh let and hands its frame to the
        # next; a raise at the bottom adds every frame still on the
        # chain to the traceback, which must hold only the final hop's
        # frame -- a hop that kept its frame would appear too
        mod = await self.load_module()
        try:
            await mod.raising_loop(200)
        except ValueError as exc:
            names = [frame.f_globals["__koskari_trace__"]["name"]
                     for frame, _ in traceback.walk_tb(exc.__traceback__)
                     if "__koskari_trace__" in frame.f_globals]
            self.assertEqual(names, ["raising_loop"])
        else:
            self.fail("raising_loop did not raise")


class TestTailCallInHand(unittest.IsolatedAsyncioTestCase):
    """
    A tail call whose callee completes in hand leaves the extents open
    above the calling frame, which goes on to close them
    """

    forms = (
        'let_call', 'let_let_call', 'let_names', 'let_star', 'let_apply',
        'let_values', 'let_demand_call', 'let_demand_apply', 'loop_call',
        'loop_let_call', 'foreach_call', 'foreach_demand_call')


    async def load(self):
        mod = new_module('tests.reproducers.tail_extent_drop')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return vars(mod)


    def callees(self, ns):
        gen = ns['gen']
        return (
            ('function', gen),
            ('bound method', ns['holder'].gen),
            ('demand', demand(gen)),
            ('partial', partial(gen)))


    async def test_generator_function(self):
        ns = await self.load()
        for form in self.forms:
            for name, f in self.callees(ns):
                with self.subTest(form=form, callee=name):
                    res = await ns[form](f, 3)
                    self.assertEqual(list(res), [0, 1, 2])
                    res = demand_call(ns[form], f, 3)
                    self.assertEqual(list(res), [0, 1, 2])


    async def test_refused_arguments(self):
        ns = await self.load()
        for form in self.forms:
            for name, f in (('generator', ns['no_args_gen']),
                            ('function', ns['no_args'])):
                with self.subTest(form=form, callee=name):
                    with self.assertRaises(TypeError):
                        await ns[form](f, 3)
                    with self.assertRaises(TypeError):
                        demand_call(ns[form], f, 3)


    async def test_replaced_frame_keeps_the_depth(self):
        ns = await self.load()
        limit = get_frame_depth_limit()
        set_frame_depth_limit(50)
        try:
            for form in ('partial_hops', 'foreach_hops', 'demand_hops'):
                with self.subTest(form=form):
                    self.assertEqual(await ns[form](500), "done")
                    self.assertEqual(demand_call(ns[form], 500), "done")
        finally:
            set_frame_depth_limit(limit)


# The end.
