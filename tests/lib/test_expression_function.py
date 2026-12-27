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
Tests for Expression, Function, and make_callable.

Programs are expressed as lists of [opname, arg] (e.g. ["CONST", 42],
["RETURN", 1]). build_code turns these into Code; build_expr adds a
namespace and optional value bindings. make_callable(code, ns) produces
a callable; calling it returns a Coroutine. Names are bound via the
namespace (VAR); callables are not put in CONST.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""

import asyncio
import unittest

import pytest

from koskari.lib import (
    BoundMethod, Code, Expression, FormalsSpec, Function, FunctionSpec,
    NamespaceSpec, OpCode, symbol)
from tests import make_callable
from tests.lib.opcode import _lower_instr


pytestmark = pytest.mark.phase_lib


def _op(name):
    """
    Map string opcode name to OpCode enum member
    """

    return getattr(OpCode, name)


def build_code(code, local_syms=None, name="expr"):
    """
    Build Code from a list of [opname, arg] with string opcode names.

    :param code: Sequence of [op, arg] (e.g. [["CONST", 42], ["RETURN", 1]])
    :param local_syms: Optional sequence of local names for the namespace spec
    :param name: Code name for debugging
    :return: Code instance
    """

    if local_syms is None:
        local_syms = ()
    elif not isinstance(local_syms, (tuple, list)):
        local_syms = (local_syms,)

    nspec = NamespaceSpec(None, tuple(local_syms), ())
    instr = tuple(_lower_instr(op, arg) for op, arg in code)
    return Code(nspec, instr, name)


def build_expr(code, local_syms=None, values=None, name="expr"):
    """
    Build Code and namespace; optionally bind names (for VAR) via values.

    :param code: Sequence of [op, arg] as in build_code
    :param local_syms: Optional sequence of local names (must include keys of
        values if values is provided)
    :param values: Optional dict of name -> value to store in the namespace
    :param name: Code name
    :return: (code, ns) for use with make_callable(code, ns)()
    """

    if values:
        # ordered dedup, declared locals first: slot order is part of
        # the code's contract with its formals
        syms = list(local_syms or ())
        syms.extend(k for k in values if k not in syms)
        local_syms = tuple(syms)

    c = build_code(code, local_syms=local_syms, name=name)
    nspec = NamespaceSpec(None, local_syms, ())
    ns = nspec.get_namespace(None)
    if values:
        for k, v in values.items():
            ns.store(k, v)
    return (c, ns)


class TestExpression(unittest.IsolatedAsyncioTestCase):
    """
    Tests for Expression(code, ns) and make_callable(code, ns)
    """

    async def test_expression_call_returns_coroutine(self):
        """
        Calling an Expression returns an awaitable coroutine
        """

        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        expr = make_callable(code, ns)
        coro = expr()
        self.assertTrue(hasattr(coro, 'send'))
        self.assertTrue(hasattr(coro, '__await__'))
        with self.assertWarnsRegex(
                RuntimeWarning, "^coroutine 'expr' was never awaited$"):
            del coro


    async def test_expression_call_completes_with_value(self):
        """
        Driving the coroutine from expr() yields StopIteration with value
        """

        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        expr = make_callable(code, ns)
        result = await expr()
        self.assertEqual(result, 42)


class TestMakeCallableExpression(unittest.IsolatedAsyncioTestCase):
    """
    make_callable(code, ns) with no formals returns an Expression
    """

    async def test_make_callable_no_formals_returns_expression(self):
        """
        make_callable(code, ns)() runs and returns value
        """

        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        result = await make_callable(code, ns)()
        self.assertEqual(result, 42)


class TestFunction(unittest.IsolatedAsyncioTestCase):
    """
    Tests for Function(code, ns, formals_spec) and make_callable with formals
    """

    async def test_make_callable_no_formals_is_expression(self):
        """
        make_callable(code, ns)() returns a coroutine
        """
        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 42)


    async def test_make_callable_with_formals_binds_and_runs(self):
        """
        make_callable with formals_spec returns Function; call binds args and runs
        """
        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(('x',), None, ('y',))
        fn = make_callable(code, base_ns, fspec)
        result = await fn(1, y=2)
        self.assertEqual(result, 42)


class TestCodeAssembly(unittest.IsolatedAsyncioTestCase):
    """
    Assembly via Code.expression(parent_ns) and Code.function(formals, parent_ns).

    Same inputs as sibilant-ceval ByteCode.expression(parent) and
    ByteCode.function(formals, parent); both return callables that return
    a Coroutine when called.
    """

    async def test_code_expression_parent_returns_expression(self):
        """
        Code.expression(parent_ns) returns an Expression
        """
        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        expr = code.expression(ns)
        self.assertIsInstance(expr, Expression)


    async def test_code_expression_call_returns_coroutine(self):
        """
        Calling the result of Code.expression(ns) returns a coroutine
        """
        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        expr = code.expression(ns)
        coro = expr()
        self.assertTrue(hasattr(coro, 'send'))
        self.assertTrue(hasattr(coro, '__await__'))
        with self.assertWarnsRegex(
                RuntimeWarning, "^coroutine 'expr' was never awaited$"):
            del coro


    async def test_code_expression_run_to_completion(self):
        """
        Code.expression(ns)(); drive coroutine to completion
        """
        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        expr = code.expression(ns)
        result = await expr()
        self.assertEqual(result, 42)


    async def test_code_function_formals_parent_returns_function(self):
        """
        Code.function(formals, parent_ns) returns a Function
        """
        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(('x',), None, ('y',))
        formals = fspec()  # FormalsSpec() => Formals with no defaults
        fn = code.function(formals, base_ns)
        self.assertIsInstance(fn, Function)


    async def test_code_function_call_returns_coroutine(self):
        """
        Calling the result of Code.function(formals, parent_ns) returns a coroutine
        """
        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(('x',), None, ('y',))
        formals = fspec()
        fn = code.function(formals, base_ns)
        coro = fn(1, y=2)
        self.assertTrue(hasattr(coro, 'send'))
        self.assertTrue(hasattr(coro, '__await__'))
        with self.assertWarnsRegex(
                RuntimeWarning, "^coroutine 'expr' was never awaited$"):
            del coro


    async def test_code_function_run_to_completion(self):
        """
        Code.function(formals, parent_ns)(*args, **kwargs); drive coroutine
        """
        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(('x',), None, ('y',))
        formals = fspec()
        fn = code.function(formals, base_ns)
        result = await fn(1, y=2)
        self.assertEqual(result, 42)


    async def test_return_two_values_sync(self):
        """
        RETURN 2 with two values on stack returns a tuple (sync, no await)
        """
        code, ns = build_expr([
            ["CONST", 42],
            ["CONST", 52],
            ["RETURN", 2],
        ])
        result = await make_callable(code, ns)()
        self.assertEqual(result, (42, 52))


class TestAsyncAwait(unittest.IsolatedAsyncioTestCase):
    """
    Async tests: await make_callable(...)() with real koskari code
    """

    async def test_await_expression_add(self):
        """
        await make_callable(code, ns)() runs koskari addition and returns the result
        """

        code, ns = build_expr([
            ["CONST", 10],
            ["CONST", 32],
            ["OBJECT_ADD", 2],
            ["RETURN", 1],
        ])
        expr = make_callable(code, ns)
        result = await expr()
        self.assertEqual(result, 42)


    async def test_await_expression_add_other(self):
        """
        make_callable(code, ns)(), await it; koskari code does addition
        """

        code, ns = build_expr([
            ["CONST", 7],
            ["CONST", 35],
            ["OBJECT_ADD", 2],
            ["RETURN", 1],
        ])
        expr = make_callable(code, ns)
        result = await expr()
        self.assertEqual(result, 42)


    async def test_koskari_awaits_python_awaitable_then_adds_one(self):
        """
        Koskari code loads a callable from the namespace, calls it (Python
        async function), awaits the result, adds 1, and returns. Verifies
        the VM properly awaits and that we use namespace binding not CONST.
        """

        capture = []
        async def get_value():
            """
            Python awaitable that returns 41
            """
            capture.append(1)
            await asyncio.sleep(0)
            capture.append(2)
            return 41

        def get_value_sync():
            capture.append(3)
            return 51

        values = {
            "get_value": get_value,
            "get_value_sync": get_value_sync,
        }
        code, ns = build_expr([
            ["VAR", "get_value"],
            ["CALL", 0],
            ["CONST", 1],
            ["OBJECT_ADD", 2],
            ["VAR", "get_value_sync"],
            ["CALL", 0],
            ["CONST", 1],
            ["OBJECT_ADD", 2],
            ["RETURN", 2],
        ], values=values)

        expr = make_callable(code, ns)
        self.assertEqual(capture, [])

        coro = expr()
        self.assertEqual(capture, [])
        self.assertIsNotNone(coro)

        result = await coro
        self.assertEqual(result, (42, 52))
        self.assertEqual(capture, [1, 2, 3])


class TestFunctionDescriptor(unittest.IsolatedAsyncioTestCase):
    """
    Tests for KosFunction descriptor protocol (__get__) and KosBoundMethod
    """

    async def test_function_get_via_class_returns_self(self):
        """
        KosFunction.__get__(None, owner) returns the function (class access)
        """

        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(('self',), None, ())
        formals = fspec()
        fn = code.function(formals, base_ns)
        result = fn.__get__(None, type(None))
        self.assertIs(result, fn)


    async def test_function_get_via_instance_returns_bound_method(self):
        """
        KosFunction.__get__(obj, owner) returns KosBoundMethod (instance access)
        """

        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(('self',), None, ())
        formals = fspec()
        fn = code.function(formals, base_ns)
        obj = object()
        result = fn.__get__(obj, type(obj))
        self.assertIsInstance(result, BoundMethod)
        self.assertIs(result.__self__, obj)
        self.assertIs(result.__func__, fn)


    async def test_bound_method_call_prepends_self(self):
        """
        Calling a bound method passes self as first argument
        """

        code, base_ns = build_expr([
            ["VAR", "self"],
            ["CONST", 1],
            ["OBJECT_ADD", 2],
            ["RETURN", 1],
        ])
        fspec = FormalsSpec(('self',), None, ())
        formals = fspec()
        fn = code.function(formals, base_ns)
        obj = 41
        bm = fn.__get__(obj, type(obj))
        result = await bm()
        self.assertEqual(result, 42)


    async def test_bound_method_via_class_dict_and_instance_access(self):
        """
        KosFunction in class dict; access via instance triggers __get__,
        returns bound method that can be called.
        """

        code, base_ns = build_expr([
            ["VAR", "self"],
            ["CONST", 1],
            ["OBJECT_ADD", 2],
            ["RETURN", 1],
        ])
        fspec = FormalsSpec(('self',), None, ())
        formals = fspec()
        fn = code.function(formals, base_ns)

        class Box:
            def __init__(self, val):
                self.val = val
            def __add__(self, other):
                return self.val + other

        Box.add_one = fn
        c = Box(41)
        bm = c.add_one
        self.assertIsInstance(bm, BoundMethod)
        self.assertIs(bm.__self__, c)
        result = await bm()
        self.assertEqual(result, 42)


    async def test_apply_with_bound_method_flattens(self):
        """
        apply(obj.method, args) flattens when method is KosFunction in class
        """

        code, base_ns = build_expr([
            ["VAR", "self"],
            ["VAR", "x"],
            ["OBJECT_ADD", 2],
            ["RETURN", 1],
        ])
        fspec = FormalsSpec(('self', 'x'), None, ())
        formals = fspec()
        fn = code.function(formals, base_ns)

        class Box:
            def __init__(self, val):
                self.val = val
            def __add__(self, other):
                return self.val + other

        Box.add = fn
        c = Box(35)
        import koskari.lib as lib
        apply_code, ns = build_expr([
            ["VAR", "apply"],
            ["VAR", "c"],
            ["ATTR", "add"],
            ["CONST", (7,)],
            ["CALL", 2],
            ["RETURN", 1],
        ], values={"apply": lib.apply, "c": c})
        result = await make_callable(apply_code, ns)()
        self.assertEqual(result, 42)


class TestConstruction(unittest.IsolatedAsyncioTestCase):
    """
    An Expression or Function is complete the moment it exists:
    construction takes its arguments in __new__, so __new__ alone
    refuses, and a later __init__ call changes nothing
    """

    async def test_new_alone_refuses(self):
        with self.assertRaises(TypeError):
            Expression.__new__(Expression)
        with self.assertRaises(TypeError):
            Function.__new__(Function)

    async def test_construction_checks_its_arguments(self):
        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec((), None, ())
        with self.assertRaises(TypeError):
            Expression(code, "not a namespace")
        with self.assertRaises(TypeError):
            Expression("not code", ns)
        with self.assertRaises(TypeError):
            Function(code, "not a namespace", fspec)
        with self.assertRaises(TypeError):
            Function(code, ns, "not a formals spec")

    async def test_init_after_construction_changes_nothing(self):
        code, ns = build_expr([["CONST", 42], ["RETURN", 1]])
        other, other_ns = build_expr([["CONST", 7], ["RETURN", 1]])
        fspec = FormalsSpec((), None, ())

        expr = Expression(code, ns)
        expr.__init__(other, other_ns)
        self.assertIs(expr.code, code)
        self.assertEqual(await expr(), 42)

        fn = Function(code, ns, fspec)
        fn.__init__(other, other_ns, fspec)
        self.assertIs(fn.code, code)
        self.assertEqual(await fn(), 42)


class TestFormalsAgainstCodeLocals(unittest.IsolatedAsyncioTestCase):
    """
    A function's formals are laid out first in its namespace and the
    code's fast rows index the code's own local order, so the two must
    agree on their common prefix. Either may be the longer one. A
    disagreement is refused at construction by every constructor that
    pairs formals with code
    """

    def two_locals(self):
        return build_expr([
            ["VAR", "a"],
            ["VAR", "b"],
            ["RETURN", 2],
        ], local_syms=("a", "b"))


    async def test_function_refuses_reordered_formals(self):
        code, ns = self.two_locals()
        with self.assertRaises(TypeError) as cm:
            Function(code, ns, FormalsSpec(("b", "a"), None, ()))
        self.assertIn("'b'", str(cm.exception))
        self.assertIn("'a'", str(cm.exception))


    async def test_code_function_refuses_foreign_formal(self):
        code, ns = self.two_locals()
        with self.assertRaises(TypeError):
            code.function(FormalsSpec(("t", "a"), None, ())(), ns)


    async def test_function_spec_refuses_reordered_formals(self):
        code, ns = self.two_locals()
        with self.assertRaises(TypeError):
            FunctionSpec("f", FormalsSpec(("b", "a"), None, ()), code)


    async def test_formals_shorter_than_locals_construct(self):
        code, ns = self.two_locals()
        fn = Function(code, ns, FormalsSpec(("a",), None, ()))
        self.assertIsInstance(fn, Function)


    async def test_formals_longer_than_locals_bind_by_slot(self):
        code, ns = self.two_locals()
        fn = Function(code, ns, FormalsSpec(("a", "b", "c"), None, ()))
        self.assertEqual((1, 2), await fn(1, 2, 3))


    async def test_matching_formals_bind_by_slot(self):
        code, ns = self.two_locals()
        fn = Function(code, ns, FormalsSpec(("a", "b"), None, ()))
        self.assertEqual((1, 2), await fn(1, 2))
        spec = FunctionSpec("f", FormalsSpec(("a", "b"), None, ()), code)
        self.assertEqual((1, 2), await spec({}, ns)(1, 2))


class TestFunctionSpecName(unittest.TestCase):
    """
    A FunctionSpec's name is None or a str
    """

    def build(self, name):
        code = Code(
            NamespaceSpec("t", (), ()),
            [[OpCode.CONST, "pizza"], [OpCode.RETURN, 1]], "t")
        return FunctionSpec(name, FormalsSpec(), code)


    def refused(self, name):
        with self.assertRaisesRegex(
                TypeError, "^function spec name must be None or str, not "):
            self.build(name)


    def test_none_name_is_accepted(self):
        self.assertIsNone(self.build(None).name)


    def test_str_name_is_accepted(self):
        self.assertEqual(self.build("tacos").name, "tacos")


    def test_int_name_is_refused(self):
        self.refused(7)


    def test_bytes_name_is_refused(self):
        self.refused(b"tacos")


    def test_symbol_name_is_refused(self):
        self.refused(symbol("tacos"))


    def test_function_spec_name_is_refused(self):
        self.refused(self.build("beer"))


# The end.
