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
tests.importer.test_item_several_keys

An item access with two or more keys, (item foo a b), which is how
foo[a b] reads, is an access by the one tuple key #(a b). The same
holds where the access is a place, for set!, inplace, del!, take!, ref
and bind!.
Runs at phase_basics because the place forms are macros from bootstrap.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import unittest

import pytest

from koskari.compile import Compiler
from koskari.lib import Module, ModuleNamespace
from koskari.reader import default_reader, source_str


pytestmark = pytest.mark.phase_basics


class Recorder:
    """
    Records the key each item operation was given
    """

    def __init__(self):
        self.seen = []


    def __getitem__(self, key):
        self.seen.append(('get', key))
        return 10


    def __setitem__(self, key, value):
        self.seen.append(('set', key, value))


    def __delitem__(self, key):
        self.seen.append(('del', key))


class TestItemSeveralKeys(unittest.IsolatedAsyncioTestCase):


    def compile_expr(self, src_str, **defns):
        import koskari.builtins as builtins
        bltns = dict(vars(builtins))
        bltns.update(defns)

        mod_ns = ModuleNamespace("test", bltns)
        module = Module(mod_ns)
        source = default_reader.read(source_str(src_str, __file__))
        compiler = Compiler("<unittest>", module, filename=__file__)
        fragment = compiler.compile_expression(source)
        return fragment.as_expression(mod_ns)


    async def run_on(self, src_str, obj=None):
        rec = Recorder() if obj is None else obj
        expr = self.compile_expr(src_str, rec=rec)
        return rec, await expr()


    async def test_read(self):
        rec, result = await self.run_on("(item rec 1 2)")
        self.assertEqual(result, 10)
        self.assertEqual(rec.seen, [('get', (1, 2))])


    async def test_three_keys(self):
        rec, result = await self.run_on('(item rec 1 "b" 3)')
        self.assertEqual(rec.seen, [('get', (1, "b", 3))])


    async def test_one_key_is_not_gathered(self):
        rec, result = await self.run_on("(item rec 1)")
        self.assertEqual(rec.seen, [('get', 1)])


    async def test_keys_are_evaluated(self):
        rec, result = await self.run_on(
            "(let [[a 4]] (item rec (slice None) (slice 0 a)))")
        self.assertEqual(rec.seen, [('get', (slice(None), slice(0, 4)))])


    async def test_same_as_a_tuple_key(self):
        data = {(1, 2): "x"}
        rec, result = await self.run_on(
            "#((item rec 1 2) (item rec #(1 2)))", data)
        self.assertEqual(result, ("x", "x"))


    async def test_set(self):
        rec, result = await self.run_on('(set! (item rec 1 2) "v")')
        self.assertEqual(rec.seen, [('set', (1, 2), "v")])


    async def test_inplace(self):
        rec, result = await self.run_on("(incr! (item rec 1 2) 5)")
        self.assertEqual(
            rec.seen, [('get', (1, 2)), ('set', (1, 2), 15)])


    async def test_del(self):
        rec, result = await self.run_on("(del! (item rec 1 2))")
        self.assertEqual(rec.seen, [('del', (1, 2))])


    async def test_take(self):
        rec, result = await self.run_on("(take! (item rec 1 2))")
        self.assertEqual(result, 10)
        self.assertEqual(rec.seen, [('get', (1, 2)), ('del', (1, 2))])


    async def test_ref(self):
        rec, result = await self.run_on(
            '(let [[r (ref (item rec 1 2))]] (r.store "v") (deref r))')
        self.assertEqual(result, 10)
        self.assertEqual(
            rec.seen, [('set', (1, 2), "v"), ('get', (1, 2))])


    async def test_bind(self):
        rec, result = await self.run_on(
            '(let [] (var b) (bind! b (item rec 1 2)) (set! b "v") b)')
        self.assertEqual(result, 10)
        self.assertEqual(
            rec.seen, [('set', (1, 2), "v"), ('get', (1, 2))])


# The end.
