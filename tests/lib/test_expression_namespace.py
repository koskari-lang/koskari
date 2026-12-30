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
tests.lib.test_expression_namespace

Top-level code whose namespace spec lists externs: it runs in a
namespace holding those refs over its module, and reads and writes the
module as code without externs does

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import gc
import sys
import unittest
import weakref

import pytest

from koskari.lib import (
    Code, Expression, ExpressionNamespace, FormalsSpec, Module,
    ModuleNamespace, NamespaceSpec)
from tests.lib.opcode import build_code


pytestmark = pytest.mark.phase_lib


SYM = "origin.x"


class TestExpressionNamespace(unittest.IsolatedAsyncioTestCase):


    def setUp(self):
        self.origin = ModuleNamespace("origin", {"len": len})
        self.origin["x"] = 1
        sys.modules["origin"] = Module(self.origin)
        self.addCleanup(sys.modules.pop, "origin", None)
        self.module = ModuleNamespace("user", {"len": len})


    def root(self, rows, written=False):
        """
        An Expression in the user module of rows, whose spec lists the
        origin's x
        """

        spec = NamespaceSpec(
            "root", (), (), (), ((SYM, "origin", "x", written),))
        code = Code(spec, build_code(rows).soften(), "root")
        return Expression(code, self.module, inject_externs=True)


    async def test_reads_the_origin(self):
        expr = self.root([["VAR", SYM], ["RETURN", 1]])
        self.assertEqual(await expr(), 1)
        self.origin["x"] = 2
        self.assertEqual(await expr(), 2)
        self.assertEqual(self.module.keys(), [])
        self.assertEqual(list(self.module.refs), [])


    async def test_writes_the_origin(self):
        expr = self.root([
            ["VAR_STORE_CONST", (SYM, 7, 0, 0)], ["RETURN", 0]], True)
        await expr()
        self.assertEqual(self.origin["x"], 7)
        self.assertFalse(self.module.bound(SYM))


    async def test_module_names_go_to_the_module(self):
        await self.root([
            ["VAR_STORE_CONST", ("y", 3, 0, 0)], ["RETURN", 0]])()
        self.assertEqual(self.module.keys(), ["y"])
        self.assertEqual(self.module["y"], 3)
        self.assertEqual(
            await self.root([["VAR", "y"], ["RETURN", 1]])(), 3)

        await self.root([["VAR_CLEAR", "y"], ["RETURN", 0]])()
        self.assertTrue(self.module.bound("y"))
        self.assertNotIn("y", self.module)


    async def test_declaration_is_bound_and_empty_in_the_module(self):
        await self.root([["VAR_REF", "y"], ["POP", 1], ["RETURN", 0]])()
        self.assertTrue(self.module.bound("y"))
        self.assertNotIn("y", self.module)


    async def test_same_name_in_both_modules(self):
        """
        The extern's sym is not the name: the user's x stays the user's
        """

        self.module["x"] = "user"
        self.assertEqual(
            await self.root([["VAR", "x"], ["RETURN", 1]])(), "user")
        self.assertEqual(
            await self.root([["VAR", SYM], ["RETURN", 1]])(), 1)


    async def test_builtins_are_the_modules(self):
        self.assertIs(
            await self.root([["VAR", "len"], ["RETURN", 1]])(), len)


    async def test_unbound_names(self):
        with self.assertRaises(NameError) as caught:
            await self.root([["VAR", "nope"], ["RETURN", 1]])()
        self.assertEqual(str(caught.exception), "No such reference: nope")

        del self.origin["x"]
        with self.assertRaises(NameError) as caught:
            await self.root([["VAR", SYM], ["RETURN", 1]])()
        self.assertIn("origin.x", str(caught.exception))


    async def test_locals_and_globals_are_the_module(self):
        for op in ("LOCALS", "GLOBALS"):
            result = await self.root([[op, 0], ["RETURN", 1]])()
            self.assertIs(result, self.module)
            self.assertNotIn(SYM, result)
            self.assertNotIn(SYM, result.refs)


    async def test_function_uses_module_globals(self):
        inner = Code(
            NamespaceSpec("f", (), ("y",), ()),
            build_code([
                ["VAR", "y"], ["VAR_STORE_CONST", ("y", 6, 0, 0)],
                ["RETURN", 1]]).soften(), "f")
        fspec = inner.function_spec(FormalsSpec())
        self.module["y"] = 5
        self.module["__name__"] = "user"
        fn = await self.root([
            ["CONST", fspec], ["BUILD_FUNCTION", ((), (), 0, 0)],
            ["RETURN", 1]])()
        self.assertEqual(await fn(), 5)
        self.assertEqual(self.module["y"], 6)
        self.assertEqual(fn.__module__, "user")


    async def test_inline_scope_captures_the_extern(self):
        let = NamespaceSpec("let", ("z",), (SYM,), ())
        value = await self.root([
            ["PUSH_NS", (let, None, 0, 0)],
            ["FAST", 1],
            ["POP_NS", 1],
            ["RETURN", 1]])()
        self.assertEqual(value, 1)


    async def test_code_without_externs_runs_on_the_module(self):
        code = build_code([["LOCALS", 0], ["RETURN", 1]])
        expr = Expression(code, self.module)
        self.assertIs(expr.ns, self.module)
        self.assertIs(await expr(), self.module)


    def test_stray_reference_behaves_as_the_module(self):
        self.module["y"] = 5
        ns = self.root([["RETURN", 0]]).ns
        self.assertIs(type(ns), ExpressionNamespace)
        self.assertIs(ns.parent, self.module)
        self.assertEqual(ns.name, "user")
        self.assertEqual(ns.keys(), ["y"])
        self.assertEqual(ns.items(), [("y", 5)])
        self.assertEqual(ns.values(), [5])
        self.assertEqual(list(ns), ["y"])
        self.assertEqual(len(ns), 1)
        self.assertEqual(ns["y"], 5)
        self.assertNotIn(SYM, ns)
        self.assertIsNone(ns.get(SYM))
        ns["w"] = 1
        self.assertEqual(self.module["w"], 1)
        with self.assertRaises(KeyError):
            ns[SYM]
        with self.assertRaises(TypeError):
            ns.copy()


    def extern_read(self):
        """
        Code that reads the origin's x, and its spec
        """

        spec = NamespaceSpec(
            "root", (), (), (), ((SYM, "origin", "x", False),))
        rows = [["VAR", SYM], ["RETURN", 1]]
        return Code(spec, build_code(rows).soften(), "root"), spec


    async def test_namespace_is_used_as_given(self):
        """
        Without inject_externs the Expression runs in the namespace it
        was given, which holds no extern
        """

        code, _spec = self.extern_read()
        expr = Expression(code, self.module)
        self.assertIs(expr.ns, self.module)
        with self.assertRaises(NameError):
            await expr()


    async def test_namespace_built_from_the_spec(self):
        """
        A namespace from get_expression_namespace holds the externs,
        and an Expression given it runs in it
        """

        code, spec = self.extern_read()
        ns = spec.get_expression_namespace(self.module)
        self.assertIs(type(ns), ExpressionNamespace)
        self.assertIs(ns.parent, self.module)
        expr = Expression(code, ns)
        self.assertIs(expr.ns, ns)
        self.assertEqual(await expr(), 1)


    def test_refs_view_is_the_parents(self):
        code, spec = self.extern_read()
        ns = spec.get_expression_namespace(self.module)
        self.assertNotIn(SYM, ns.refs)
        self.assertEqual(list(ns.refs), list(self.module.refs))


    def test_not_constructible(self):
        with self.assertRaises(TypeError):
            ExpressionNamespace()
        with self.assertRaises(TypeError):
            ExpressionNamespace("x", self.module)


    def test_unloaded_origin_refuses_the_expression(self):
        spec = NamespaceSpec(
            "root", (), (), (), ((SYM, "origin", "x", False),))
        code = Code(spec, build_code([["RETURN", 0]]).soften(), "root")
        del sys.modules["origin"]
        with self.assertRaises(ImportError):
            Expression(code, self.module, inject_externs=True)


    async def test_cycle_through_a_function_collects(self):
        inner = build_code([["RETURN", 0]], name="f")
        self.module["f"] = await self.root([
            ["CONST", inner.function_spec(FormalsSpec())],
            ["BUILD_FUNCTION", ((), (), 0, 0)],
            ["RETURN", 1]])()
        gone = weakref.ref(self.module["f"])
        self.module = None
        gc.collect()
        self.assertIsNone(gone())


# The end.
