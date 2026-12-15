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
tests.reproducers.test_splat_order

Full-stack reproducer: the operands of a collecting form are evaluated
left to right, and a splat is iterated where it is written, before the
operand after it is evaluated. Holds for a call, a tuple, list, set and
dict literal, and a quasiquote splice.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'splat_order.ki')

_IN_ORDER = ['A', 'A-step', 'b', 'C', 'C-step']


class Logged:
    """
    A mapping, not a dict, whose reading as a keyword splat is recorded
    """

    def __init__(self, log, tag):
        self.log = log
        self.tag = tag


    def keys(self):
        self.log.append(self.tag + "-keys")
        return [self.tag]


    def __getitem__(self, key):
        return 1


class TestSplatOrder(unittest.IsolatedAsyncioTestCase):


    async def load(self):
        mod = new_module('tests.reproducers.splat_order')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    async def test_positional_splats_step_where_written(self):
        ns = await self.load()
        for name in ('tuple-splats', 'list-splats', 'set-splats',
                     'quasi-splices'):
            with self.subTest(form=name):
                log = []
                await ns[name](log)
                self.assertEqual(log, _IN_ORDER)


    async def test_call_splats_step_before_later_arguments(self):
        ns = await self.load()
        log = []
        await ns['call-splats'](log)
        self.assertEqual(log, _IN_ORDER + ['k'])

        log = []
        await ns['call-splat-then-value'](log)
        self.assertEqual(log, ['A', 'A-step', 'b'])


    async def test_a_lone_splat_steps_before_a_keyword_value(self):
        ns = await self.load()
        log = []
        await ns['call-lone-splat-then-keyword'](log)
        self.assertEqual(log, ['A', 'A-step', 'k'])


    async def test_a_splat_steps_before_a_keyword_splat(self):
        ns = await self.load()
        log = []
        await ns['call-splat-then-keyword-splat'](log, Logged(log, 'M'))
        self.assertEqual(log, ['A', 'A-step', 'M', 'M-keys'])


    async def test_keyword_splats_are_read_where_written(self):
        ns = await self.load()
        log = []
        await ns['call-keyword-splats'](
            log, Logged(log, 'M'), Logged(log, 'N'))
        self.assertEqual(log, ['M', 'M-keys', 'k', 'N', 'N-keys'])

        log = []
        got = await ns['dict-splats'](
            log, Logged(log, 'M'), Logged(log, 'N'))
        self.assertEqual(log, ['k', 'M', 'M-keys', 'N', 'N-keys'])
        self.assertEqual(got, {"k": 3, "M": 1, "N": 1})


    async def test_a_splice_steps_before_a_dotted_tail(self):
        ns = await self.load()
        log = []
        await ns['quasi-splice-then-tail'](log)
        self.assertEqual(log, ['A', 'A-step', 't'])


    async def test_a_settled_splice_keeps_a_pair_whole(self):
        ns = await self.load()
        first = (await ns['quasi-splice-of-pairs']([1, 2], [3], 9))
        self.assertEqual(first, "(a 1 2 9 3 z)")


    async def test_constants_after_a_splat_change_nothing(self):
        ns = await self.load()
        log = []
        self.assertEqual(
            await ns['splat-then-constants'](log), (1, 7, 8))
        self.assertEqual(log, ['A', 'A-step'])


# The end.
