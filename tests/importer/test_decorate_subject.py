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
Tests for compile/decorate-subject and the compile/decorate fold from
_functions.ki

compile/decorate peels one decorator per expansion into
compile/decorate-subject, whose default arm invokes the decorator
expression on the subject and whose shape arms handle body-less extent
forms: let, with, and parameterize graft the subject in as the form's
body, while call-with and call-parameterize wrap the subject in a
forwarding function that enters the extent per invocation.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import functools
import inspect
import unittest
from textwrap import dedent

import pytest

from koskari.asyncio import coroutine_fn
from koskari.compile import Compiler
from koskari.exceptions import CompilerError, UncaughtCompilerError
from koskari.lib import Module, ModuleNamespace
from koskari.module import load_module_source_async, new_module
from koskari.reader import default_reader, source_str


pytestmark = pytest.mark.phase_basics


class ContextRecorder:
    """
    Context manager class recording instantiations and enter/exit
    events into shared lists
    """

    def __init__(self, log, made):
        self.log = log
        self.made = made


    def __call__(self):
        inst = _RecorderInstance(self.log)
        self.made.append(inst)
        return inst


class _RecorderInstance:

    def __init__(self, log):
        self.log = log


    def __enter__(self):
        self.log.append("enter")
        return self


    def __exit__(self, exc_type, exc_val, exc_tb):
        self.log.append("exit")
        return False


class Unsigned:
    """
    An async callable that reports no signature: inspect.signature
    raises ValueError for it on every supported Python
    """

    @property
    def __signature__(self):
        raise ValueError("no signature found")


    async def __call__(self, *args, **kwargs):
        return args, kwargs


class TestDecorateSubject(unittest.IsolatedAsyncioTestCase):
    """
    Behavioral tests for the decorate fold and each decorate-subject
    arm. Requires import koskari.builtins so the macros are present for
    expansion.
    """

    def compile_expr(self, src_str, lineno=1, **defns):
        import koskari.builtins as builtins
        bltns = vars(builtins)
        if defns:
            bltns = dict(bltns)
            bltns.update(defns)

        mod_ns = ModuleNamespace("test", bltns)
        module = Module(mod_ns)
        source = default_reader.read(
            source_str(src_str, __file__, line_no=lineno))
        compiler = Compiler("<unittest>", module, filename=__file__)
        fragment = compiler.compile_expression(source)
        return fragment.as_expression(mod_ns), module


    async def test_empty_decorate_is_subject(self):
        """
        (decorate [] subject) evaluates to the subject unchanged
        """

        expr, _mod = self.compile_expr("(decorate [] 42)")
        self.assertEqual(42, await expr())


    async def test_default_arm_invokes(self):
        """
        decorate-subject with a non-shape decorator invokes it on the
        subject
        """

        src = """
        (begin
          (def inc [v] (+ v 1))
          (decorate-subject inc 41))
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual(42, await expr())


    async def test_decorators_apply_outermost_first(self):
        """
        Stacked runtime decorators nest with the first listed outermost
        """

        src = """
        (begin
          (def d1 [v] f"1<{v}>")
          (def d2 [v] f"2<{v}>")
          (decorate [d1 d2] "x"))
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual("1<2<x>>", await expr())


    async def test_hoisting_binds_decorated_define(self):
        """
        A decorated define binds the wrapped function under its name
        """

        src = """
        (begin
          (def d1 [fn] (lambda [x] (fn (fn x))))
          (decorate [d1] (def add3 [x] (+ x 3)))
          (add3 1))
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual(7, await expr())


    async def test_decorator_over_demand_binds_decorated_value(self):
        """
        A decorator stacked over demand on a def binds the decorator's
        result, applied to the demand wrapper, under its name
        """

        src = """
        (begin
          (var seen #[])
          (def tag [x] (begin (seen.append (type x).__name__) "DECORATED"))
          (decorate [tag demand] (def cached [n] n))
          (#list seen cached))
        """
        expr, _mod = self.compile_expr(src)
        seen, cached = await expr()
        self.assertEqual(["demand"], seen)
        self.assertEqual("DECORATED", cached)


    async def test_decorator_over_coroutine_fn_binds_decorated_value(self):
        src = """
        (begin
          (var seen #[])
          (def tag [x] (begin (seen.append (type x).__name__) "DECORATED"))
          (decorate [tag coroutine-fn] (def co [n] n))
          (#list seen co))
        """
        expr, _mod = self.compile_expr(src)
        seen, co = await expr()
        self.assertEqual(["function"], seen)
        self.assertEqual("DECORATED", co)


    async def test_class_binds_decorated_value(self):
        src = """
        (begin
          (var seen #[])
          (def tag [x] (begin (seen.append (type x).__name__) x))
          (decorate [tag] (class DC [] (var x :: int 0)))
          (#list seen DC))
        """
        expr, _mod = self.compile_expr(src)
        seen, dc = await expr()
        self.assertEqual(["type"], seen)
        self.assertEqual("DC", dc.__name__)
        self.assertEqual(0, dc.x)


    async def test_define_global_binds_decorated_value(self):
        src = """
        (begin
          (var seen #[])
          (def tag [x] (begin (seen.append (type x).__name__) "DECORATED"))
          (decorate [tag] (global def gl [n] n))
          (#list seen gl))
        """
        expr, _mod = self.compile_expr(src)
        seen, gl = await expr()
        self.assertEqual(["function"], seen)
        self.assertEqual("DECORATED", gl)


    async def test_let_arm_closes_over_definition(self):
        """
        A body-less let grafts around the function, giving a private
        mutable binding that persists across calls
        """

        src = """
        (begin
          (decorate [(let [[c 0]])]
            (def counter [] (incr! c) c))
          #[(counter) (counter) (counter)])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual([1, 2, 3], await expr())


    async def test_let_arm_binding_stays_private(self):
        """
        The grafted let binding shadows and never leaks to module scope
        """

        src = """
        (begin
          (var c "module-c")
          (decorate [(let [[c 0]])]
            (def counter [] (incr! c) c))
          (counter)
          (counter)
          #[(counter) c])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual([3, "module-c"], await expr())


    async def test_with_arm_grafts_immediate_extent(self):
        """
        A body-less with over a plain form runs enter, body, exit now
        and delivers the body value
        """

        log = []
        made = []
        src = """
        (decorate [(with [(cm)])]
          (begin
            (log.append "body")
            "val"))
        """
        expr, _mod = self.compile_expr(
            src, cm=ContextRecorder(log, made), log=log)
        self.assertEqual("val", await expr())
        self.assertEqual(["enter", "body", "exit"], log)


    async def test_parameterize_arm_grafts_immediate_extent(self):
        """
        A body-less parameterize over a plain form scopes the value to
        the form and restores the ambient value after
        """

        src = """
        (begin
          (define-parameter deco-vol-a "quiet")
          (var inside
            (decorate [(parameterize [[deco-vol-a "loud"]])]
              (begin deco-vol-a)))
          #[inside deco-vol-a])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual(["loud", "quiet"], await expr())


    async def test_call_with_arm_wraps_per_invocation(self):
        """
        call-with enters a fresh extent per call, forwards arguments,
        and delivers the wrapped function's value
        """

        log = []
        made = []
        src = """
        (begin
          (decorate [(call-with [(cm)])]
            (def shout [w]
              (log.append w)
              w))
          (var r1 (shout "a"))
          (var r2 (shout "b"))
          #[r1 r2])
        """
        expr, _mod = self.compile_expr(
            src, cm=ContextRecorder(log, made), log=log)
        self.assertEqual(["a", "b"], await expr())
        self.assertEqual(
            ["enter", "a", "exit", "enter", "b", "exit"], log)
        self.assertEqual(2, len(made))
        self.assertIsNot(made[0], made[1])


    async def test_call_parameterize_arm_wraps_per_invocation(self):
        """
        call-parameterize makes the extent visible during the call and
        gone after it
        """

        src = """
        (begin
          (define-parameter deco-vol-b "quiet")
          (decorate [(call-parameterize [[deco-vol-b "loud"]])]
            (def speak [] deco-vol-b))
          #[(speak) deco-vol-b])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual(["loud", "quiet"], await expr())


    async def test_coroutine_fn_over_call_with(self):
        """
        coroutine-fn over a call-with wrapper delivers a coroutine
        function whose Python call returns an awaitable, while the
        call-with wrapper on its own is a plain function
        """

        log = []
        made = []
        src = """
        (begin
          (decorate [coroutine-fn (call-with [(cm)])]
            (def co [n] (* n 2)))
          (decorate [(call-with [(cm)])]
            (def pl [n] n))
          #[co pl])
        """
        expr, _mod = self.compile_expr(
            src, cm=ContextRecorder(log, made), log=log)
        co, pl = await expr()
        self.assertTrue(inspect.iscoroutinefunction(co))
        r = co(4)
        self.assertTrue(inspect.isawaitable(r))
        self.assertEqual(8, await r)
        self.assertEqual(["enter", "exit"], log)
        self.assertFalse(inspect.iscoroutinefunction(pl))


    async def test_call_with_over_coroutine_fn_is_plain(self):
        """
        call-with wraps a coroutine function as it wraps any other: the
        wrapper is a plain function, not a second coroutine function
        """

        log = []
        made = []
        src = """
        (begin
          (decorate [(call-with [(cm)]) coroutine-fn]
            (def co [n] (* n 2)))
          co)
        """
        expr, _mod = self.compile_expr(
            src, cm=ContextRecorder(log, made), log=log)
        co = await expr()
        self.assertFalse(inspect.iscoroutinefunction(co))
        self.assertEqual("co", co.__name__)
        self.assertEqual(8, await co(4))
        self.assertEqual(["enter", "exit"], log)


    async def test_coroutine_fn_over_call_parameterize(self):
        """
        coroutine-fn over a call-parameterize wrapper delivers a
        coroutine function whose Python call returns an awaitable, while
        the call-parameterize wrapper on its own is a plain function
        """

        src = """
        (begin
          (define-parameter deco-vol-d "quiet")
          (decorate [coroutine-fn (call-parameterize [[deco-vol-d "loud"]])]
            (def co [n] #[n deco-vol-d]))
          (decorate [(call-parameterize [[deco-vol-d "loud"]])]
            (def pl [n] n))
          #[co pl])
        """
        expr, _mod = self.compile_expr(src)
        co, pl = await expr()
        self.assertTrue(inspect.iscoroutinefunction(co))
        r = co(4)
        self.assertTrue(inspect.isawaitable(r))
        self.assertEqual([4, "loud"], await r)
        self.assertFalse(inspect.iscoroutinefunction(pl))


    async def test_coroutine_fn_refuses_call_when_made(self):
        """
        A coroutine-fn function is a Python function and a coroutine
        function. Over a function whose parameters are all required, a
        call they do not admit raises TypeError when it is made, with
        no coroutine returned
        """

        src = """
        (begin
          (decorate [coroutine-fn]
            (def app [scope receive send] (+ scope receive send)))
          app)
        """
        expr, _mod = self.compile_expr(src)
        app = await expr()
        self.assertTrue(inspect.isfunction(app))
        self.assertTrue(inspect.iscoroutinefunction(app))

        with self.assertRaises(TypeError):
            app()
        with self.assertRaises(TypeError):
            app(1, 2)
        with self.assertRaises(TypeError):
            app(1, 2, 3, 4)
        with self.assertRaises(TypeError):
            app(1, 2, 3, extra=4)
        with self.assertRaises(TypeError):
            app(1, 2, 3, scope=4)

        self.assertEqual(6, await app(1, 2, 3))
        self.assertEqual(6, await app(1, 2, send=3))


    async def test_coroutine_fn_passes_every_parameter_kind(self):
        """
        Defaulted, rest, keyword-only and extra-keyword parameters all
        reach the function through a coroutine-fn wrapper, and a missing
        required keyword-only argument raises when the call is made
        """

        src = """
        (begin
          (decorate [coroutine-fn]
            (def opt [a (b 10) flag: True *: rest only: 5 need **: kw]
              #[a b flag rest only need kw]))
          opt)
        """
        expr, _mod = self.compile_expr(src)
        opt = await expr()

        with self.assertRaises(TypeError):
            opt()
        with self.assertRaises(TypeError):
            opt(1)

        self.assertEqual(
            [1, 10, True, (), 5, 2, {}],
            await opt(1, need=2))
        self.assertEqual(
            [1, 7, True, (), 8, 2, {}],
            await opt(1, need=2, b=7, only=8))
        self.assertEqual(
            [1, 2, 3, (4, 5), 5, 6, {"z": 9}],
            await opt(1, 2, 3, 4, 5, need=6, z=9))


    async def test_coroutine_fn_parameter_name_not_an_identifier(self):
        """
        A parameter whose name is no Python identifier keeps that name
        through a coroutine-fn wrapper, and is passed by it as a keyword
        """

        src = """
        (begin
          (decorate [coroutine-fn]
            (def dash [left-side right-side: 2] #[left-side right-side]))
          dash)
        """
        expr, _mod = self.compile_expr(src)
        dash = await expr()

        with self.assertRaises(TypeError):
            dash()

        self.assertEqual([1, 2], await dash(1))
        self.assertEqual(
            [1, 3], await dash(**{"left-side": 1, "right-side": 3}))


    async def test_coroutine_fn_optional_parameters_checked_on_await(self):
        """
        Past the required parameters a coroutine-fn wrapper passes its
        arguments through: an excess positional or an unknown keyword
        returns a coroutine, and raises TypeError when that is awaited
        """

        src = """
        (begin
          (decorate [coroutine-fn]
            (def co [n (scale 2)] (* n scale)))
          co)
        """
        expr, _mod = self.compile_expr(src)
        co = await expr()

        with self.assertRaises(TypeError):
            co()

        coro = co(1, 2, 3)
        with self.assertRaises(TypeError):
            await coro
        coro = co(1, extra=2)
        with self.assertRaises(TypeError):
            await coro


    async def test_coroutine_fn_by_ref_default_left_out(self):
        """
        A by-ref parameter with a default can be left out through a
        coroutine-fn wrapper, and the function binds its own default
        """

        src = """
        (begin
          (decorate [coroutine-fn]
            (def tally [n &total: 5]
              (set! total (+ total n))
              total))
          tally)
        """
        expr, _mod = self.compile_expr(src)
        tally = await expr()

        self.assertEqual(7, await tally(2))
        self.assertEqual(8, await tally(3))


    async def test_coroutine_fn_over_partial_refuses_call_when_made(self):
        """
        coroutine-fn over a partial names the required parameters the
        partial leaves open, and a call that leaves one of those out
        raises TypeError when it is made
        """

        src = """
        (begin
          (def app [scope receive send] (+ scope receive send))
          (coroutine-fn (partial app 1)))
        """
        expr, _mod = self.compile_expr(src)
        app = await expr()
        self.assertTrue(inspect.iscoroutinefunction(app))

        with self.assertRaises(TypeError):
            app()
        with self.assertRaises(TypeError):
            app(2)
        with self.assertRaises(TypeError):
            app(2, 3, 4)

        self.assertEqual(6, await app(2, 3))
        self.assertEqual(6, await app(2, send=3))


    async def test_coroutine_fn_own_parameters_over_wrapped(self):
        """
        A function that names parameters of its own keeps them under
        coroutine-fn, whatever the function it wraps takes
        """

        async def inner(x, y):
            return [x, y]

        @functools.wraps(inner)
        async def outer(y, x):
            return await inner(x, y)

        src = "(coroutine-fn outer)"
        expr, _mod = self.compile_expr(src, outer=outer)
        co = await expr()

        self.assertEqual([1, 2], await co(x=1, y=2))
        self.assertEqual([2, 1], await co(1, 2))
        with self.assertRaises(TypeError):
            co(1)


    async def test_coroutine_fn_variadic_wrapper_not_looked_through(self):
        """
        A variadic function that supplies an argument to the function
        it wraps is taken as variadic by coroutine-fn, which requires
        nothing of the caller on the wrapped function's behalf
        """

        async def inner(db, x):
            return [db, x]

        @functools.wraps(inner)
        async def outer(*args, **kwds):
            return await inner("db", *args, **kwds)

        src = "(coroutine-fn outer)"
        expr, _mod = self.compile_expr(src, outer=outer)
        co = await expr()

        self.assertEqual(["db", 1], await co(1))
        self.assertEqual(["db", 2], await co(x=2))


    async def test_coroutine_fn_keeps_original_as_wrapped(self):
        """
        The function coroutine-fn was given is the result's __wrapped__,
        and inspect.signature reports that function's whole signature
        """

        src = """
        (begin
          (def plain [n (scale 2)] (* n scale))
          #[plain (coroutine-fn plain)])
        """
        expr, _mod = self.compile_expr(src)
        plain, co = await expr()

        self.assertIs(plain, co.__wrapped__)
        self.assertEqual("plain", co.__name__)
        self.assertEqual(
            inspect.signature(plain), inspect.signature(co))


    async def test_coroutine_fn_over_dashed_rest_keeps_required(self):
        """
        A function whose rest formal is no Python identifier still
        reports its signature, so its required parameter is named on
        the result and the rest is left to the variadics
        """

        src = """
        (begin
          (def bake [crust *: more-toppings] #[crust more-toppings])
          #[bake (coroutine-fn bake)])
        """
        expr, _mod = self.compile_expr(src)
        bake, co = await expr()

        self.assertEqual(
            "(crust, *args)",
            str(inspect.signature(co, follow_wrapped=False)))
        self.assertEqual(
            inspect.signature(bake), inspect.signature(co))
        self.assertEqual(["thin", ("ham", "olive")],
                         await co("thin", "ham", "olive"))


    async def test_coroutine_fn_names_kept_clear(self):
        """
        A function or parameter named as the wrapper names its own
        bindings is still the one called and the one passed
        """

        src = """
        (begin
          (decorate [coroutine-fn]
            (def fn [args kwargs (more 1)] #[args kwargs more]))
          fn)
        """
        expr, _mod = self.compile_expr(src)
        fn = await expr()

        self.assertEqual("fn", fn.__name__)
        self.assertEqual([1, 2, 1], await fn(1, 2))
        self.assertEqual([1, 2, 3], await fn(1, kwargs=2, more=3))


    async def test_coroutine_fn_refuses_reserved_names(self):
        """
        A function Python could not define, one named __debug__ or
        requiring a parameter of that name, is refused when coroutine-fn
        is applied, and is an ordinary function without it
        """

        src = """
        (begin
          (def plain [__debug__] __debug__)
          plain)
        """
        expr, _mod = self.compile_expr(src)
        plain = await expr()
        self.assertEqual(4, await plain(4))

        for src in (
                "(decorate [coroutine-fn] (def co [__debug__] __debug__))",
                "(decorate [coroutine-fn] (def __debug__ [n] n))"):
            with self.subTest(src=src):
                expr, _mod = self.compile_expr(src)
                with self.assertRaises((ValueError, SyntaxError)):
                    await expr()


    async def test_coroutine_fn_over_callable_with_no_signature(self):
        """
        A callable that reports no signature gets variadic parameters
        alone: any call returns a coroutine, and the arguments reach
        the callable when it is awaited
        """

        co = coroutine_fn(Unsigned())

        self.assertTrue(inspect.iscoroutinefunction(co))
        self.assertEqual(
            "(*args, **kwargs)",
            str(inspect.signature(co, follow_wrapped=False)))
        self.assertEqual(((), {}), await co())
        self.assertEqual(((1, 2), {"k": 3}), await co(1, 2, k=3))


    async def test_coroutine_fn_over_call_with_checks_on_await(self):
        """
        A call-with wrapper takes any arguments, so coroutine-fn over
        one requires none: a call the wrapped function does not admit
        returns a coroutine, and raises TypeError when that is awaited
        """

        log = []
        made = []
        src = """
        (begin
          (decorate [coroutine-fn (call-with [(cm)])]
            (def co [n (scale 2)] (* n scale)))
          co)
        """
        expr, _mod = self.compile_expr(
            src, cm=ContextRecorder(log, made), log=log)
        co = await expr()

        coro = co()
        self.assertEqual([], log)
        with self.assertRaises(TypeError):
            await coro
        self.assertEqual(["enter", "exit"], log)

        self.assertEqual(8, await co(4))
        self.assertEqual(12, await co(4, scale=3))


    async def test_call_with_wrapper_answers_for_original(self):
        """
        The delivered wrapper carries the original's identity metadata
        and the __wrapped__ chain
        """

        log = []
        made = []
        src = """
        (begin
          (decorate [(call-with [(cm)])]
            (define [shout w]
              \"\"\"
              original docstring
              \"\"\"
              w))
          shout)
        """
        expr, _mod = self.compile_expr(
            src, cm=ContextRecorder(log, made), log=log)
        fn = await expr()
        self.assertEqual("shout", fn.__name__)
        self.assertEqual("shout", fn.__qualname__)
        self.assertIn("original docstring", fn.__doc__)
        self.assertEqual("shout", fn.__wrapped__.__name__)


    async def test_decorate_wraps_merges_dict(self):
        """
        decorate-wraps copies identity metadata and __dict__ entries and
        sets __wrapped__ on the wrapper
        """

        src = """
        (begin
          (var a (function aname [x] x))
          (setattr a "mark" "m1")
          (def b [x] x)
          (decorate-wraps a b)
          #[(is b.__wrapped__ a) b.mark b.__name__])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual([True, "m1", "aname"], await expr())


    async def test_let_stacks_with_call_parameterize(self):
        """
        A lexical graft outside a per-call extent: both apply on every
        invocation
        """

        src = """
        (begin
          (define-parameter deco-vol-c "v0")
          (decorate [(let [[n 0]])
                             (call-parameterize [[deco-vol-c "v1"]])]
            (def f []
              (incr! n)
              f"{n}:{deco-vol-c}"))
          #[(f) (f)])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual(["1:v1", "2:v1"], await expr())


    async def test_entry_point_arm_binds_slot_and_name(self):
        """
        entry-point binds the subject as the module's __entry__ and
        delivers it unchanged, so the def binds the same function
        """

        src = """
        (begin
          (decorate [entry-point] (def main [] 7))
          #[(is __entry__ main) (main)])
        """
        expr, mod = self.compile_expr(src)
        self.assertEqual([True, 7], await expr())
        self.assertIs(vars(mod)["__entry__"], vars(mod)["main"])


    async def test_entry_point_under_runtime_decorator(self):
        """
        A runtime decorator outside entry-point sees the function the
        slot holds; the name binds what the outer decorator returns
        """

        src = """
        (begin
          (def tag [f] (setattr f "tagged" True) f)
          (decorate [tag entry-point] (def main [] 1))
          #[(is __entry__ main) main.tagged])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual([True, True], await expr())


    async def test_entry_point_over_lambda_value(self):
        """
        entry-point over a value subject stores that value
        """

        src = """
        (begin
          (var f (decorate [entry-point] (lambda [] 2)))
          #[(is __entry__ f) (__entry__)])
        """
        expr, _mod = self.compile_expr(src)
        self.assertEqual([True, 2], await expr())


class TestDecoratorLineKeywords(unittest.IsolatedAsyncioTestCase):
    """
    A decorator called with a keyword argument on a bare @ line
    """

    async def load(self, src):
        module = new_module("decoratorlinetest")
        ns = vars(module)
        ns['__file__'] = "<decoratorlinetest>"
        await load_module_source_async(module, dedent(src))
        return ns


    async def test_bare_line_keyword_argument(self):
        ns = await self.load("""
        import-from functools lru_cache

        @lru_cache maxsize: 8
        def tacos [x]:
          + x 1

        var served (tacos 1)
        """)
        self.assertEqual(2, ns['served'])
        self.assertEqual(8, ns['tacos'].cache_info().maxsize)


    async def test_bare_line_keyword_argument_in_class(self):
        ns = await self.load("""
        import-from functools lru_cache

        class Lunch []:
          @staticmethod
          @lru_cache maxsize: 8
          def tacos [x]:
            + x 1

        var served (Lunch.tacos 1)
        """)
        self.assertEqual(2, ns['served'])
        self.assertEqual(8, ns['Lunch'].tacos.cache_info().maxsize)


    async def test_parenthesised_keyword_argument(self):
        # control
        ns = await self.load("""
        import-from functools lru_cache

        @(lru_cache maxsize: 8)
        def tacos [x]:
          + x 1

        var served (tacos 1)
        """)
        self.assertEqual(2, ns['served'])
        self.assertEqual(8, ns['tacos'].cache_info().maxsize)


class TestDecoratorBlocks(unittest.IsolatedAsyncioTestCase):
    """
    A decorator taking its arguments from a block, and decorators either
    side of a comment line
    """

    async def load(self, src):
        module = new_module("decoratorblocktest")
        ns = vars(module)
        ns['__file__'] = "<decoratorblocktest>"
        await load_module_source_async(module, dedent(src))
        return ns


    async def test_block_decorator_arguments(self):
        ns = await self.load("""
        import-from functools lru_cache

        @lru_cache:
          maxsize: 8
          typed: True
        def tacos [x]:
          + x 1

        var served (tacos 1)
        """)
        self.assertEqual(2, ns['served'])
        self.assertEqual(8, ns['tacos'].cache_info().maxsize)
        self.assertTrue(ns['tacos'].cache_parameters()['typed'])


    async def test_block_decorator_in_class(self):
        ns = await self.load("""
        import-from functools lru_cache

        class Lunch []:
          @staticmethod
          @lru_cache:
            maxsize: 8
          def tacos [x]:
            + x 1

        var served (Lunch.tacos 1)
        """)
        self.assertEqual(2, ns['served'])
        self.assertEqual(8, ns['Lunch'].tacos.cache_info().maxsize)


    async def test_comment_line_between_decorators(self):
        # both decorators apply to the function, outermost first
        ns = await self.load("""
        def pizza [f]:
          def served [x]:
            * 10 (f x)
          served

        def beer [f]:
          def served [x]:
            + 1 (f x)
          served

        @pizza
        ; cold
        @beer
        def tacos [x]:
          x

        var lunch (tacos 2)
        """)
        self.assertEqual(30, ns['lunch'])


    async def test_one_line_decorator_arguments(self):
        # control
        ns = await self.load("""
        import-from functools lru_cache

        @lru_cache maxsize: 8 typed: True
        def tacos [x]:
          + x 1

        var served (tacos 1)
        """)
        self.assertEqual(2, ns['served'])
        self.assertEqual(8, ns['tacos'].cache_info().maxsize)



class TestDecoratedSyntax(unittest.IsolatedAsyncioTestCase):
    """
    A decorator over a syntax definition wraps the expression that
    builds the transformer, and the transformer is bound as an
    undecorated one is
    """

    async def load(self, src):
        module = new_module("decoratedsyntaxtest")
        ns = vars(module)
        ns['__file__'] = "<decoratedsyntaxtest>"
        await load_module_source_async(module, dedent(src))
        return ns


    async def test_runtime_decorator_takes_the_transformer(self):
        ns = await self.load("""
        var seen (list)

        def note [s]:
          (seen.append (attr (type s) __name__))
          s

        @note
        syntax twice:
          syntax-rules []:
            case (_ v):
              (+ v v)

        var tacos (twice 4)
        """)
        self.assertEqual(["Syntax"], ns['seen'])
        self.assertEqual(8, ns['tacos'])
        self.assertIn("compile/twice", ns)


    async def test_let_decorator_leaves_the_syntax_bound(self):
        ns = await self.load("""
        @let [[pizza 5]]
        syntax twice:
          syntax-rules []:
            case (_ v):
              (+ v v)

        var tacos (twice 4)
        """)
        self.assertEqual(8, ns['tacos'])
        self.assertNotIn("pizza", ns)


    async def test_docstring_is_kept(self):
        ns = await self.load("""
        def note [s] s

        @note
        syntax twice:
          "Doubles its argument"
          syntax-rules []:
            case (_ v):
              (+ v v)
        """)
        self.assertIn("Doubles its argument", ns['compile/twice'].__doc__)


    async def test_define_syntax_subject(self):
        ns = await self.load("""
        (def note [s] s)
        (decorate [note]
          (define-syntax twice (syntax-rules [] [(_ v) (+ v v)])))
        (var tacos (twice 4))
        """)
        self.assertEqual(8, ns['tacos'])


    async def test_macro_rules_subject(self):
        ns = await self.load("""
        def note [s] s

        @note
        syntax twice:
          macro-rules []:
            case (_ v):
              `(+ ,v ,v)

        var tacos (twice 4)
        """)
        self.assertEqual(8, ns['tacos'])


    async def test_refused_inside_a_body(self):
        with self.assertRaises(CompilerError) as caught:
            await self.load("""
            def note [s] s

            def beer []:
              @note
              syntax inner:
                syntax-rules []:
                  case (_):
                    1
              (inner)
            """)
        self.assertIn(
            "a decorated syntax is a module binding", str(caught.exception))


    async def test_transformer_must_be_a_form(self):
        with self.assertRaises(CompilerError) as caught:
            await self.load("""
            def note [s] s

            (decorate [note] (syntax inner tacos))
            """)
        self.assertNotIsInstance(caught.exception, UncaughtCompilerError)
        self.assertIn("transformer", str(caught.exception))
        self.assertIn("inner", str(caught.exception))



class TestDecorateSubjectExtension(unittest.IsolatedAsyncioTestCase):
    """
    An arm a module registers on decorate-subject with extend-syntax
    is found when that module decorates a form
    """

    async def load(self, src):
        module = new_module("decorateextensiontest")
        ns = vars(module)
        ns['__file__'] = "<decorateextensiontest>"
        await load_module_source_async(module, dedent(src))
        return ns


    async def test_registered_arm_applies(self):
        ns = await self.load("""
        extend-syntax compile/decorate-subject:
          syntax-rules [shout]:
            case (decorate-subject shout subject):
              (let [[inner subject]]
                (lambda [x] (.upper (inner x))))

        @shout
        def greet [name]:
          f"hi {name}"

        var served (greet "tacos")
        """)
        self.assertEqual("HI TACOS", ns['served'])


    async def test_core_arms_remain(self):
        ns = await self.load("""
        extend-syntax compile/decorate-subject:
          syntax-rules [shout]:
            case (decorate-subject shout subject):
              subject

        @let [[pizza 3]]
        def beer []:
          pizza

        var served (beer)
        """)
        self.assertEqual(3, ns['served'])


# The end.
