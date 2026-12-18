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
Tests for call-attr opcodes: CALL_ATTR (obj on stack); CALL_FAST_ATTR /
CALL_FAST_ATTR_NAMES (obj from fast slot); CALL_VAR_ATTR / CALL_VAR_ATTR_NAMES
(obj from VAR by name). EXTRA shapes and stack layouts match each opcode's
schema; resolves obj.attr and invokes with (obj, *args) for unbound fn, else
(*args).
"""

import asyncio
import pytest
import sys

from koskari.lib import (
    FormalsSpec, KoskariSyncViolation, NamespaceSpec, demand)
from tests import make_callable
from tests.lib.opcode import CevalTest, build_code, build_expr


pytestmark = pytest.mark.phase_lib


class TestCallAttr(CevalTest):

    async def test_call_attr_zero_args_str_upper(self):
        """
        CALL_ATTR ("upper", 0): "hello".upper() -> "HELLO"
        Stack: [obj="hello"]
        """

        code, ns = build_expr([
            ["CONST", "hello"],
            ["CALL_ATTR", ("upper", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, "HELLO")


    async def test_call_attr_one_arg_str_split(self):
        """
        CALL_ATTR ("split", 1): "a-b-c".split("-") -> ["a", "b", "c"]
        Stack: [obj, arg_0]
        """

        code, ns = build_expr([
            ["CONST", "a-b-c"],
            ["CONST", "-"],
            ["CALL_ATTR", ("split", 1, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, ["a", "b", "c"])


    async def test_call_attr_two_args_str_replace(self):
        """
        CALL_ATTR ("replace", 2): "hello".replace("l", "L") -> "heLLo"
        """

        code, ns = build_expr([
            ["CONST", "hello"],
            ["CONST", "l"],
            ["CONST", "L"],
            ["CALL_ATTR", ("replace", 2, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, "heLLo")


    async def test_call_attr_missing_attr_raises(self):
        """
        CALL_ATTR on object without attribute raises AttributeError
        """

        code, ns = build_expr([
            ["CONST", 42],
            ["CALL_ATTR", ("nonexistent", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        with self.assertRaises(AttributeError) as ctx:
            await fn()
        self.assertIn("int", str(ctx.exception))
        self.assertIn("nonexistent", str(ctx.exception))


    async def test_call_attr_missing_attr_message_and_context(self):
        """
        CALL_ATTR on a missing name raises the message getattr would, with
        the name and receiver recorded on the exception where the Python
        version has those fields
        """

        class Box(object):
            pass

        box = Box()
        code, ns = build_expr([
            ["CONST", box],
            ["CALL_ATTR", ("missing", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        with self.assertRaises(AttributeError) as ctx:
            await fn()
        exc = ctx.exception
        self.assertEqual(
            str(exc), "'Box' object has no attribute 'missing'")
        if sys.version_info >= (3, 10):
            self.assertEqual(exc.name, "missing")
            self.assertIs(exc.obj, box)


    async def test_call_attr_non_callable_raises(self):
        """
        CALL_ATTR when resolved attr is not callable raises TypeError.
        (1).numerator is 1, an int, not callable.
        """

        code, ns = build_expr([
            ["CONST", 1],
            ["CALL_ATTR", ("numerator", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        with self.assertRaises(TypeError) as ctx:
            await fn()
        self.assertIn("not callable", str(ctx.exception))
        self.assertIn("int", str(ctx.exception))


class TestCallAttrUnboundPath(CevalTest):
    """
    Unbound plain instance method path (PyFunction returned without __get__).
    Resolver returns descriptor; caller invokes fn(obj, *args).
    """

    async def test_call_attr_unbound_python_method(self):
        """
        Python class with def method; resolver returns unbound function.
        """

        class C:
            def add_one(self, x):
                return x + 1

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["CONST", 41],
            ["CALL_ATTR", ("add_one", 1, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 42)


class TestCallAttrMutableDescriptorType(CevalTest):
    """
    A class attribute whose class gains __get__ after a warm call
    """

    async def test_call_attr_class_attribute_gaining_get_is_bound(self):
        """
        CALL_ATTR calls the __get__ result once the class attribute's
        class gains __get__, not the raw attribute
        """

        class Callee(object):
            def __call__(self, *args):
                return "raw"

        class Host(object):
            meth = Callee()
        host = Host()
        code, ns = build_expr([
            ["CONST", host],
            ["CALL_ATTR", ("meth", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        self.assertEqual(await fn(), "raw")
        self.assertEqual(await fn(), "raw")
        Callee.__get__ = lambda self, obj, tp=None: (lambda: "bound")
        self.assertEqual(host.meth(), "bound")
        self.assertEqual(await fn(), "bound")


class TestCallAttrInstanceDictShadow(CevalTest):
    """
    Instance dict shadows class attribute. Resolver finds name in __dict__.
    """

    async def test_call_attr_instance_dict_callable(self):
        """
        Instance has callable in __dict__ that shadows class.
        """

        class C:
            pass

        c = C()
        c.m = lambda: 99
        code, ns = build_expr([
            ["CONST", c],
            ["CALL_ATTR", ("m", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 99)


class TestCallAttrGetattr(CevalTest):
    """
    __getattr__ fallback when attribute not found by normal lookup.
    """

    async def test_call_attr_getattr_fallback(self):
        """
        Object with __getattr__ that returns a callable.
        """

        class C:
            def __getattr__(self, name):
                if name == "dynamic":
                    return lambda x: x * 2
                raise AttributeError(name)

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["CONST", 21],
            ["CALL_ATTR", ("dynamic", 1, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 42)


class TestCallAttrProperty(CevalTest):
    """
    Data descriptor (property) returning a callable.
    """

    async def test_call_attr_property_returns_callable(self):
        """
        Property returns a callable (not a plain function); bound path.
        Uses a callable instance so we do not hit is_plain_instance_method.
        """

        class CallableResult:
            def __call__(self):
                return 123

        class C:
            @property
            def getter(self):
                return CallableResult()

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["CALL_ATTR", ("getter", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 123)


class TestCallAttrCustomGetattribute(CevalTest):
    """
    Custom __getattribute__ (tp_getattro != PyObject_GenericGetAttr).
    Resolver delegates to PyObject_GetAttr.
    """

    async def test_call_attr_custom_getattribute(self):
        """
        Class overriding __getattribute__; resolver delegates to PyObject_GetAttr.
        Uses callable instance so we hit bound path (not is_plain_instance_method).
        """

        class CallableResult:
            def __call__(self):
                return 456

        class C:
            def __getattribute__(self, name):
                if name == "custom":
                    return CallableResult()
                return object.__getattribute__(self, name)

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["CALL_ATTR", ("custom", 0, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 456)


    async def test_call_attr_custom_getattribute_plain_function(self):
        """
        If custom __getattribute__ returns a plain function object, CALL_ATTR
        must not inject self again.
        """

        class C:
            def __getattribute__(self, name):
                if name == "f":
                    return lambda x: x + 1
                return object.__getattribute__(self, name)

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["CONST", 41],
            ["CALL_ATTR", ("f", 1, 0, 0)],
            ["RETURN", 1],
        ])
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 42)


class TestCallFastAttrNames(CevalTest):
    """
    CALL_FAST_ATTR_NAMES: obj from fast slot, stack [pos..., kw...]
    """

    async def test_call_fast_attr_names_zero_args(self):
        """
        obj.upper() with obj in slot 0
        """

        code, ns = build_expr([
            ["CONST", "hello"],
            ["FAST_STORE", 0],
            ["CALL_FAST_ATTR_NAMES", (0, "upper", (), 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, "HELLO")


    async def test_call_fast_attr_names_one_pos(self):
        """
        obj.split(sep) with obj in slot 0
        """

        code, ns = build_expr([
            ["CONST", "a-b-c"],
            ["FAST_STORE", 0],
            ["CONST", "-"],
            ["CALL_FAST_ATTR_NAMES", (0, "split", (), 1)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, ["a", "b", "c"])


    async def test_call_fast_attr_names_with_kw(self):
        """
        obj.m(1, name: 2) with obj in slot 0
        """

        received = []

        def recorder(self, x, name=0):
            received.append((x, name))
            return None

        obj = type('Obj', (), {'m': recorder})()
        code, ns = build_expr([
            ["CONST", obj],
            ["FAST_STORE", 0],
            ["CONST", 99],
            ["CONST", 42],
            ["CALL_FAST_ATTR_NAMES", (0, "m", ("name",), 1)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        await fn()
        self.assertEqual(received, [(99, 42)])


    async def test_call_fast_attr_names_unbound_method(self):
        """
        Unbound Python method path (send_self=0)
        """

        class C:
            def add_one(self, x):
                return x + 1

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["FAST_STORE", 0],
            ["CONST", 41],
            ["CALL_FAST_ATTR_NAMES", (0, "add_one", (), 1)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 42)


class TestCallFastAttr(CevalTest):
    """
    CALL_FAST_ATTR: obj from fast slot, stack [arg_0, ..., arg_{N-1}] only.
    """

    async def test_call_fast_attr_zero_args(self):
        """
        obj.upper() with obj in slot 0
        """

        code, ns = build_expr([
            ["CONST", "hello"],
            ["FAST_STORE", 0],
            ["CALL_FAST_ATTR", (0, "upper", 0, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, "HELLO")


    async def test_call_fast_attr_one_pos(self):
        """
        obj.split(sep) with obj in slot 0
        """

        code, ns = build_expr([
            ["CONST", "a-b-c"],
            ["FAST_STORE", 0],
            ["CONST", "-"],
            ["CALL_FAST_ATTR", (0, "split", 1, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, ["a", "b", "c"])


    async def test_call_fast_attr_unbound_method(self):
        """
        Unbound Python method path (send_self=0)
        """

        class C:
            def add_one(self, x):
                return x + 1

        c = C()
        code, ns = build_expr([
            ["CONST", c],
            ["FAST_STORE", 0],
            ["CONST", 41],
            ["CALL_FAST_ATTR", (0, "add_one", 1, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        result = await fn()
        self.assertEqual(result, 42)


    async def test_call_fast_attr_missing_attr_raises(self):
        """
        CALL_FAST_ATTR on object without attribute raises AttributeError
        """

        code, ns = build_expr([
            ["CONST", 42],
            ["FAST_STORE", 0],
            ["CALL_FAST_ATTR", (0, "nonexistent", 0, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        fn = make_callable(code, ns)
        with self.assertRaises(AttributeError) as ctx:
            await fn()
        self.assertIn("int", str(ctx.exception))
        self.assertIn("nonexistent", str(ctx.exception))


class TestCallVarAttrNames(CevalTest):
    """
    CALL_VAR_ATTR_NAMES: obj from VAR (name lookup), stack [pos..., kw...]
    Uses a Function with formals so the namespace has the obj binding.
    """

    async def test_call_var_attr_names_zero_args(self):
        """
        obj.upper() with obj looked up by name (function param)
        """

        code = build_code([
            ["CALL_VAR_ATTR_NAMES", ("obj", "upper", (), 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        result = await fn("hello")
        self.assertEqual(result, "HELLO")


    async def test_call_var_attr_names_one_pos(self):
        """
        obj.split(sep) with obj by name
        """

        code = build_code([
            ["CONST", "-"],
            ["CALL_VAR_ATTR_NAMES", ("obj", "split", (), 1)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        result = await fn("a-b-c")
        self.assertEqual(result, ["a", "b", "c"])


    async def test_call_var_attr_names_with_kw(self):
        """
        obj.m(1, name: 2) with obj by name
        """

        received = []

        def recorder(self, x, name=0):
            received.append((x, name))
            return None

        obj = type('Obj', (), {'m': recorder})()
        code = build_code([
            ["CONST", 99],
            ["CONST", 42],
            ["CALL_VAR_ATTR_NAMES", ("obj", "m", ("name",), 1)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        await fn(obj)
        self.assertEqual(received, [(99, 42)])


class TestCallVarAttr(CevalTest):
    """
    CALL_VAR_ATTR: obj from VAR (name lookup), stack [arg_0, ..., arg_{N-1}] only.
    Uses a Function with formals so the namespace has the obj binding.
    """

    async def test_call_var_attr_zero_args(self):
        """
        obj.upper() with obj looked up by name (function param)
        """

        code = build_code([
            ["CALL_VAR_ATTR", ("obj", "upper", 0, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        result = await fn("hello")
        self.assertEqual(result, "HELLO")


    async def test_call_var_attr_one_pos(self):
        """
        obj.split(sep) with obj by name
        """

        code = build_code([
            ["CONST", "-"],
            ["CALL_VAR_ATTR", ("obj", "split", 1, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        result = await fn("a-b-c")
        self.assertEqual(result, ["a", "b", "c"])


    async def test_call_var_attr_unbound_method(self):
        """
        Unbound Python method path (send_self=0)
        """

        class C:
            def add_one(self, x):
                return x + 1

        c = C()
        code = build_code([
            ["CONST", 41],
            ["CALL_VAR_ATTR", ("obj", "add_one", 1, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        result = await fn(c)
        self.assertEqual(result, 42)


    async def test_call_var_attr_missing_attr_raises(self):
        """
        CALL_VAR_ATTR on object without attribute raises AttributeError
        """

        code = build_code([
            ["CALL_VAR_ATTR", ("obj", "nonexistent", 0, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        with self.assertRaises(AttributeError) as ctx:
            await fn(42)
        self.assertIn("int", str(ctx.exception))
        self.assertIn("nonexistent", str(ctx.exception))


    async def test_call_var_attr_set_only_descriptor(self):
        """
        A class attribute that defines __set__ but not __get__ is a data
        descriptor with no getter. CPython returns the descriptor object
        itself, so the call runs its __call__; the resolver must not call
        the NULL tp_descr_get slot
        """

        class SetOnly:
            def __set__(self, obj, value):
                pass

            def __call__(self, *args):
                return ("descr called", args)

        class Host:
            meth = SetOnly()

        h = Host()
        code = build_code([
            ["CONST", 1],
            ["CALL_VAR_ATTR", ("obj", "meth", 1, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))
        result = await fn(h)
        self.assertEqual(result, h.meth(1))
        self.assertEqual(result, ("descr called", (1,)))


    async def test_call_var_attr_class_rebound_during_probe(self):
        """
        A key in the instance dict whose __eq__ rebinds the class method
        runs after the class attribute was found. The first call answers
        from the attribute found first, as CPython's generic lookup does;
        later calls at the site see the rebound method
        """

        class C:
            def m(self):
                return "old"

        def new_m(self):
            return "new"

        class Key:
            armed = False

            def __hash__(self):
                return hash("m")

            def __eq__(self, other):
                if Key.armed:
                    Key.armed = False
                    C.m = new_m
                    C.m
                return False

        c = C()
        c.__dict__[Key()] = 1
        code = build_code([
            ["CALL_VAR_ATTR", ("obj", "m", 0, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))

        Key.armed = True
        self.assertEqual(await fn(c), "old")
        self.assertEqual(await fn(c), "new")
        self.assertEqual(await fn(C()), "new")


    async def test_call_var_attr_property_installed_during_probe(self):
        """
        A key in the instance dict whose __eq__ installs a property of the
        same name on the class. The first call answers from the instance
        value it found; later calls at the site go through the property
        """

        class D:
            pass

        class Key:
            armed = False

            def __hash__(self):
                return hash("m")

            def __eq__(self, other):
                if Key.armed:
                    Key.armed = False
                    D.m = property(lambda s: lambda: "prop")
                    D.m
                return False

        d = D()
        d.__dict__[Key()] = 1
        d.__dict__["m"] = lambda: "inst"
        code = build_code([
            ["CALL_VAR_ATTR", ("obj", "m", 0, 0)],
            ["RETURN", 1],
        ], local_syms=("obj",))
        nspec = NamespaceSpec(None, ("obj",), ())
        ns = nspec.get_namespace(None)
        fn = make_callable(code, ns, FormalsSpec(("obj",)))

        Key.armed = True
        self.assertEqual(await fn(d), "inst")
        self.assertEqual(await fn(d), "prop")
        self.assertEqual(d.m(), "prop")


def method_site(form, nargs):
    """
    A function of obj and nargs arguments that calls obj.m with them
    through the instruction form
    """

    names = ("obj",) + tuple(f"a{i}" for i in range(nargs))
    args = [["FAST", i + 1] for i in range(nargs)]
    calls = {
        'CALL_ATTR': [
            ["FAST", 0], *args, ["CALL_ATTR", ("m", nargs, 0, 0)]],
        'CALL_VAR_ATTR': [*args, ["CALL_VAR_ATTR", ("obj", "m", nargs, 0)]],
        'CALL_FAST_ATTR': [*args, ["CALL_FAST_ATTR", (0, "m", nargs, 0)]],
    }
    code = build_code([*calls[form], ["RETURN", 1]], local_syms=names)
    ns = NamespaceSpec(None, names, ()).get_namespace(None)
    return make_callable(code, ns, FormalsSpec(names))


def koskari_method(rows, names):
    """
    A Koskari function of names over rows
    """

    code = build_code(rows, local_syms=names, name="m")
    ns = NamespaceSpec(None, names, ()).get_namespace(None)
    return make_callable(code, ns, FormalsSpec(names))


def host(method):
    """
    An instance of a new class whose m is method
    """

    return type("Host", (), {"m": method})()


class TestCallAttrRememberedMethod(CevalTest):
    """
    One call instruction run again with the method it remembers, for
    each kind of method it can call
    """

    FORMS = ('CALL_ATTR', 'CALL_VAR_ATTR', 'CALL_FAST_ATTR')


    async def check(self, obj, args, result):
        for form in self.FORMS:
            site = method_site(form, len(args))
            for run in range(3):
                with self.subTest(form=form, run=run):
                    self.assertEqual(await site(obj, *args), result)


    async def test_python_function(self):
        await self.check(host(lambda self, a, b: (a, b)), (1, 2), (1, 2))


    async def test_native_method(self):
        class Text(str):
            m = str.replace

        await self.check(Text("hello"), ("l", "L"), "heLLo")


    async def test_many_arguments(self):
        args = tuple(range(40))
        await self.check(host(lambda self, *rest: rest), args, args)


    async def test_python_coroutine_function(self):
        async def later(self, a):
            await asyncio.sleep(0)
            return a

        await self.check(host(later), (5, ), 5)


    async def test_koskari_function(self):
        method = koskari_method(
            [["FAST", 1], ["RETURN", 1]], ("self", "a"))
        await self.check(host(method), (5, ), 5)


    async def test_demand(self):
        method = koskari_method(
            [["FAST", 1], ["RETURN", 1]], ("self", "a"))
        await self.check(host(demand(method)), (5, ), 5)


    async def test_demand_over_python_function(self):
        await self.check(host(demand(lambda self, a: a)), (5, ), 5)


    async def test_demand_refuses_to_suspend(self):
        # the frame of a remembered demand is under demand as the first
        # one is
        async def later():
            await asyncio.sleep(0)

        method = koskari_method(
            [["FAST", 1], ["CALL", 0], ["RETURN", 1]], ("self", "a"))
        obj = host(demand(method))
        for form in self.FORMS:
            site = method_site(form, 1)
            for run in range(3):
                with self.subTest(form=form, run=run):
                    with self.assertRaises(KoskariSyncViolation):
                        await site(obj, later)


    async def test_wrong_argument_count(self):
        # the failed call leaves the site good for the next class
        method = koskari_method(
            [["FAST", 0], ["RETURN", 1]], ("self", ))
        for form in self.FORMS:
            site = method_site(form, 1)
            for kind in (demand(method), method, lambda self: self):
                obj = host(kind)
                for run in range(3):
                    with self.subTest(form=form, kind=kind, run=run):
                        with self.assertRaises(TypeError):
                            await site(obj, 1)
            self.assertEqual(await site(host(lambda self, a: a), 5), 5)


    async def test_demand_initialized_again(self):
        # the demand stays on its class, so the class's version does not
        # move when it wraps another callable
        one = koskari_method([["CONST", 1], ["RETURN", 1]], ("self", ))
        two = koskari_method([["CONST", 2], ["RETURN", 1]], ("self", ))
        for form in self.FORMS:
            with self.subTest(form=form):
                method = demand(one)
                obj = host(method)
                site = method_site(form, 0)
                self.assertEqual([await site(obj) for _ in range(3)], [1] * 3)
                method.__init__(two)
                self.assertEqual([await site(obj) for _ in range(3)], [2] * 3)
                method.__init__(lambda self: 3)
                self.assertEqual([await site(obj) for _ in range(3)], [3] * 3)


    async def test_kinds_alternate(self):
        # each receiver replaces what the site remembered of the last
        one = koskari_method([["CONST", 1], ["RETURN", 1]], ("self", ))
        objs = (host(lambda self: 0), host(one), host(demand(one)))
        for form in self.FORMS:
            with self.subTest(form=form):
                site = method_site(form, 0)
                self.assertEqual(
                    [await site(obj) for _ in range(6) for obj in objs],
                    [0, 1, 1] * 6)


# The end.
