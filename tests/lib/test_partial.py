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
Tests for KosPartial: a standalone native KosCallable with the behavior of
functools.partial (duck-typed, not an isinstance match).

Covers partial behavior (binding, calling, flattening, pickling, __dict__) and
the KosCallable fast path: calling a KosPartial from koskari bytecode dispatches
through the install slot and merges bound + call-site args.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import functools
import gc
import inspect
import pickle
import sys
import unittest

import pytest

from koskari.lib import (
    FormalsSpec, KosMap, KosPartial, demand, demand_call, symbol)
from koskari.types import is_symbol
from tests import make_callable
from tests.lib.opcode import build_code, build_expr


pytestmark = pytest.mark.phase_lib


def _pyadd(a, b):
    """
    Module-level (picklable) helper used as a plain-Python inner callable.
    """

    return a + b


class Unsigned:
    """
    A callable that reports no signature: inspect.signature raises
    ValueError for it on every supported Python
    """

    @property
    def __signature__(self):
        raise ValueError("no signature found")


    def __call__(self, *args):
        return args


def _make_concat_fn():
    """
    Build a KosFunction add(a, b) -> a + b. With string arguments it is
    order-sensitive, so the result witnesses bound-before-call ordering.

    :return: KosFunction instance.
    """

    code, base_ns = build_expr([
        ["VAR", "a"],
        ["VAR", "b"],
        ["OBJECT_ADD", 2],
        ["RETURN", 1],
    ])
    fspec = FormalsSpec(("a", "b"), None, ())
    return code.function(fspec(), base_ns)


def _call_through_bytecode(callable_obj, *args):
    """
    Build and run a koskari function that calls callable_obj with args via the
    CALL opcode, driven synchronously through demand_call. This exercises the
    KosPartial install fast path.

    :return: The call result.
    """

    _, outer_ns = build_expr(
        [["CONST", 0], ["RETURN", 1]],
        local_syms=("target",),
        values={"target": callable_obj},
    )

    body = [["FAST", 0]]
    for a in args:
        body.append(["CONST", a])
    body.append(["CALL", len(args)])
    body.append(["RETURN", 1])

    outer_code = build_code(
        body,
        local_syms=(),
        closure_syms=("target",),
        name="call_partial",
    )
    outer_fn = make_callable(outer_code, outer_ns, FormalsSpec())
    return demand_call(outer_fn)


def _call_names_through_bytecode(callable_obj, pos_args, kwd_names, kwd_vals):
    """
    Build and run a koskari function that calls callable_obj through the
    CALL_NAMES opcode, whose stack is callable, positionals, keyword
    values, then the names tuple, driven synchronously through
    demand_call

    :return: The call result
    """

    _, outer_ns = build_expr(
        [["CONST", 0], ["RETURN", 1]],
        local_syms=("target",),
        values={"target": callable_obj},
    )

    body = [["FAST", 0]]
    for a in pos_args:
        body.append(["CONST", a])
    for v in kwd_vals:
        body.append(["CONST", v])
    body.append(["CONST", tuple(kwd_names)])
    body.append(["CALL_NAMES", len(pos_args)])
    body.append(["RETURN", 1])

    outer_code = build_code(
        body,
        local_syms=(),
        closure_syms=("target",),
        name="call_partial_names",
    )
    outer_fn = make_callable(outer_code, outer_ns, FormalsSpec())
    return demand_call(outer_fn)


def _pykw(*args, **kwargs):
    """
    Plain Python inner that reports what it was called with
    """

    return (args, kwargs)


class TestKosPartialBehavior(unittest.TestCase):
    """
    KosPartial reproduces functools.partial's construction and attributes.
    """

    def test_func_args_keywords(self):
        """
        func / args / keywords expose the bound callable and arguments
        """

        kp = KosPartial(_pyadd, "A", b="B")
        self.assertIs(kp.func, _pyadd)
        self.assertEqual(kp.args, ("A",))
        self.assertEqual(kp.keywords, {"b": "B"})


    def test_not_isinstance_functools_partial(self):
        """
        KosPartial is intentionally NOT in functools.partial's inheritance tree
        """

        kp = KosPartial(_pyadd, 1)
        self.assertNotIsInstance(kp, functools.partial)


    def test_keywords_defaults_to_dict(self):
        """
        keywords is always a dict, empty when none are bound
        """

        kp = KosPartial(_pyadd)
        self.assertEqual(kp.keywords, {})
        self.assertIsInstance(kp.keywords, dict)


    def test_non_str_bound_keyword_releases_the_values_it_held(self):
        """
        A bound keyword dict given a non-str key after construction
        makes the call raise TypeError, and the values the call had
        already taken hold of are released again
        """

        val = object()
        kp = KosPartial(_pyadd, b=val)
        kp.keywords[0] = "x"

        before = sys.getrefcount(val)
        with self.assertRaises(TypeError):
            kp(1)
        self.assertEqual(before, sys.getrefcount(val))


    def test_requires_callable(self):
        """
        A non-callable first argument is rejected
        """

        with self.assertRaises(TypeError):
            KosPartial(5)


    def test_requires_argument(self):
        """
        KosPartial() with no arguments is rejected
        """

        with self.assertRaises(TypeError):
            KosPartial()


    def test_nested_flatten(self):
        """
        KosPartial(KosPartial(fn, x), y) collapses to a single partial
        """

        inner = KosPartial(_pyadd, "A", b="B")
        outer = KosPartial(inner, "C", d="D")
        self.assertIs(outer.func, _pyadd)
        self.assertEqual(outer.args, ("A", "C"))
        self.assertEqual(outer.keywords, {"b": "B", "d": "D"})


    def test_instance_dict(self):
        """
        Arbitrary attributes can be set (partial carries a __dict__)
        """

        kp = KosPartial(_pyadd)
        kp.label = "x"
        self.assertEqual(kp.label, "x")
        self.assertEqual(kp.__dict__, {"label": "x"})


    def test_repr(self):
        """
        repr names the type and renders bound args/keywords
        """

        kp = KosPartial(_pyadd, 1, b=2)
        r = repr(kp)
        self.assertIn("partial(", r)
        self.assertIn("b=2", r)


    def test_pickle_roundtrip(self):
        """
        A KosPartial over a picklable callable survives pickling
        """

        kp = KosPartial(_pyadd, 1)
        kp.tag = "t"
        restored = pickle.loads(pickle.dumps(kp))
        self.assertEqual(restored(2), 3)
        self.assertEqual(restored.args, (1,))
        self.assertEqual(restored.tag, "t")


class TestKosPartialPythonCall(unittest.TestCase):
    """
    Python-side calls merge bound and call-site arguments.
    """

    def test_positional(self):
        """
        KosPartial(pyfn, 1)(2) == 3
        """

        self.assertEqual(KosPartial(_pyadd, 1)(2), 3)


    def test_keywords_merge(self):
        """
        Bound keywords reach the call (int base=2)
        """

        self.assertEqual(KosPartial(int, base=2)("10"), 2)


    def test_bound_keyword_outlives_mutation_during_call(self):
        """
        A bound keyword value reaches the callee even when code the
        callee runs first drops it from the live keywords dict: sorted
        iterates its argument before it hands key on, and the iteration
        rebinds the partial's only reference to the key function
        """

        kp = KosPartial(sorted, key=lambda v: -v)

        class Source:
            def __iter__(self):
                kp.keywords['key'] = None
                return iter([1, 3, 2])

        self.assertEqual(kp(Source()), [3, 2, 1])


    def test_bound_args_outlive_setstate_during_call(self):
        """
        Bound positionals reach the callee after code the callee runs
        replaces the partial's state, which frees the old tuple
        """

        kp = KosPartial(max, [1, 5, 3], key=lambda v: v)

        class Replace:
            def __call__(self, v):
                kp.__setstate__((max, (), {}, None))
                return v

        kp.keywords['key'] = Replace()
        self.assertEqual(kp(), 5)


class TestKosPartialDispatch(unittest.TestCase):
    """
    Calling a KosPartial from koskari bytecode routes through the install slot.
    """

    def test_flat_positional_args(self):
        """
        KosPartial(kos_fn, "A")("B") via bytecode merges to kos_fn("A", "B")
        """

        kp = KosPartial(_make_concat_fn(), "A")
        self.assertEqual(_call_through_bytecode(kp, "B"), "AB")


    def test_empty_bound_args(self):
        """
        KosPartial(kos_fn) forwards call-site args unchanged
        """

        kp = KosPartial(_make_concat_fn())
        self.assertEqual(_call_through_bytecode(kp, "A", "B"), "AB")


    def test_python_inner_fallback(self):
        """
        A KosPartial over a plain Python callable falls back to the call path
        """

        kp = KosPartial(_pyadd, "A")
        self.assertEqual(_call_through_bytecode(kp, "B"), "AB")


    def test_bound_keywords(self):
        """
        KosPartial(kos_fn, b="B")("A") via bytecode binds b by name
        """

        kp = KosPartial(_make_concat_fn(), b="B")
        self.assertEqual(_call_through_bytecode(kp, "A"), "AB")


    def test_call_keywords(self):
        """
        KosPartial(kos_fn, "A")(b="B") via bytecode binds b by name
        """

        kp = KosPartial(_make_concat_fn(), "A")
        self.assertEqual(
            _call_names_through_bytecode(kp, (), ("b",), ("B",)), "AB")


    def test_call_keyword_overrides_bound(self):
        """
        A call keyword replaces the bound keyword of the same name
        """

        kp = KosPartial(_make_concat_fn(), "A", b="X")
        self.assertEqual(
            _call_names_through_bytecode(kp, (), ("b",), ("B",)), "AB")


    def test_both_sides_override_and_new(self):
        """
        Bound and call keywords merge: the call side replaces a shared
        name and adds a new one, bound names keep their order
        """

        kp = KosPartial(_pykw, 1, x=1, y=2)
        args, kwargs = _call_names_through_bytecode(
            kp, (3,), ("y", "z"), (20, 30))
        self.assertEqual(args, (1, 3))
        self.assertEqual(kwargs, {"x": 1, "y": 20, "z": 30})
        self.assertEqual(list(kwargs), ["x", "y", "z"])


    def test_subclass_key_stored_as_plain_str(self):
        """
        A str subclass key given at creation is stored as a plain str,
        so the merge never compares through its Python methods
        """

        class Loud(str):
            def __hash__(self):
                return str.__hash__(self)

            def __eq__(self, other):
                raise AssertionError("compared through Python")

        kp = KosPartial(_pykw, **{Loud("b"): 1, "c": 2})
        self.assertEqual([type(k) for k in kp.keywords], [str, str])
        args, kwargs = _call_names_through_bytecode(
            kp, (), ("b", "d"), ("B", 4))
        self.assertEqual(args, ())
        self.assertEqual(kwargs, {"b": "B", "c": 2, "d": 4})


    def test_subclass_call_name_matches_by_text(self):
        """
        A str subclass call name binds a bound keyword by its text,
        without its Python methods running
        """

        class Loud(str):
            def __hash__(self):
                raise AssertionError("hashed through Python")

            def __eq__(self, other):
                raise AssertionError("compared through Python")

        kp = KosPartial(_pykw, b=1, c=2)
        args, kwargs = _call_names_through_bytecode(
            kp, (), (Loud("b"),), ("B",))
        self.assertEqual(args, ())
        self.assertEqual(kwargs, {"b": "B", "c": 2})


    def test_non_dict_state_dict_refused(self):
        """
        The fourth state element becomes the instance __dict__, so
        __setstate__ refuses one that is neither None nor a dict and
        leaves the partial as it was
        """

        kp = KosPartial(max, 1)
        kp.tag = "kept"
        with self.assertRaises(TypeError):
            kp.__setstate__((min, (2,), {}, 99999))
        self.assertIs(kp.func, max)
        self.assertEqual((1,), kp.args)
        self.assertEqual("kept", kp.tag)
        kp.__setstate__((min, (2,), {}, {"tag": "set"}))
        self.assertIs(kp.func, min)
        self.assertEqual("set", kp.tag)


    def test_non_str_bound_key_refused(self):
        """
        A non-str key reaching the bound keywords is refused: at
        __setstate__ on the way in, and at the call when inserted
        through the live dict
        """

        kp = KosPartial(_pykw, b=1)
        with self.assertRaises(TypeError):
            kp.__setstate__((_pykw, (), {1: 2}, None))
        kp.keywords[1] = 2
        with self.assertRaises(TypeError):
            _call_names_through_bytecode(kp, (), ("b",), ("B",))
        with self.assertRaises(TypeError):
            kp(b="B")


    def test_gc_sane(self):
        """
        KosPartial instances allocate, are GC-tracked, and collect cleanly
        """

        kps = [KosPartial(_make_concat_fn(), "A") for _ in range(50)]
        self.assertTrue(gc.is_tracked(kps[0]))
        del kps
        gc.collect()


class TestKosPartialSignature(unittest.TestCase):
    """
    inspect.signature of a KosPartial reports the parameters a call can
    still supply, as it does for a functools.partial
    """

    def assert_signature_of_callable_without_one(self, obj):
        """
        inspect.signature answers for obj as it does for a callable
        object that has no __signature__ and whose __call__ is native:
        variadic parameters from Python 3.11, ValueError before
        """

        if sys.version_info >= (3, 11):
            self.assertEqual("(*args, **kwargs)", str(inspect.signature(obj)))
        else:
            with self.assertRaises(ValueError):
                inspect.signature(obj)


    def test_positional_bound_is_dropped(self):
        sig = inspect.signature(KosPartial(_pyadd, 1))
        self.assertEqual("(b)", str(sig))


    def test_keyword_bound_becomes_keyword_only_default(self):
        sig = inspect.signature(KosPartial(_pyadd, b=2))
        self.assertEqual("(a, *, b=2)", str(sig))


    def test_matches_functools_partial(self):
        for args, kwds in (((), {}), ((1,), {}), ((), {"b": 2}),
                           ((1,), {"b": 2}), ((1, 2), {})):
            with self.subTest(args=args, kwds=kwds):
                self.assertEqual(
                    inspect.signature(functools.partial(_pyadd, *args, **kwds)),
                    inspect.signature(KosPartial(_pyadd, *args, **kwds)))


    def test_over_koskari_function(self):
        fn = _make_concat_fn()
        self.assertEqual(
            list(inspect.signature(fn).parameters)[1:],
            list(inspect.signature(KosPartial(fn, "x")).parameters))


    def test_over_koskari_function_with_dashed_rest(self):
        code, base_ns = build_expr([["CONST", 42], ["RETURN", 1]])
        fspec = FormalsSpec(("crust",), None, (), (), "more-toppings", None)
        kp = KosPartial(code.function(fspec(), base_ns), "thin")
        self.assertTrue(hasattr(kp, "__signature__"))
        self.assertEqual(
            ["more-toppings"], list(inspect.signature(kp).parameters))


    def test_nested_partial(self):
        sig = inspect.signature(KosPartial(KosPartial(_pyadd, 1), 2))
        self.assertEqual("()", str(sig))


    def test_bound_arguments_that_do_not_fit(self):
        kp = KosPartial(_pyadd, 1, 2, 3)
        self.assert_signature_of_callable_without_one(kp)


    def test_no_signature_attribute_when_arguments_do_not_fit(self):
        kp = KosPartial(_pyadd, 1, 2, 3)
        self.assertFalse(hasattr(kp, "__signature__"))
        self.assertIsNone(getattr(kp, "__signature__", None))
        with self.assertRaises(AttributeError):
            kp.__signature__


    def test_wrapper_over_partial_whose_arguments_do_not_fit(self):
        kp = KosPartial(_pyadd, 1, 2, 3)

        @functools.wraps(kp)
        def wrapper(*args, **kwargs):
            return kp(*args, **kwargs)

        self.assert_signature_of_callable_without_one(wrapper)


    def test_assigned_signature_is_reported(self):
        kp = KosPartial(_pyadd, 1)
        given = inspect.signature(_pyadd)
        kp.__signature__ = given

        self.assertIs(given, kp.__signature__)
        self.assertEqual(given, inspect.signature(kp))
        self.assertEqual({"__signature__": given}, kp.__dict__)


    def test_deleting_assigned_signature_restores_derived(self):
        kp = KosPartial(_pyadd, 1)
        kp.__signature__ = inspect.signature(_pyadd)
        del kp.__signature__

        self.assertEqual("(b)", str(inspect.signature(kp)))
        self.assertEqual({}, kp.__dict__)
        with self.assertRaises(AttributeError):
            del kp.__signature__


    def test_deleting_signature_never_assigned(self):
        kp = KosPartial(_pyadd, 1)
        with self.assertRaises(AttributeError):
            del kp.__signature__
        self.assertEqual("(b)", str(inspect.signature(kp)))


    def test_assigned_signature_where_arguments_do_not_fit(self):
        kp = KosPartial(_pyadd, 1, 2, 3)
        given = inspect.signature(_pyadd)
        kp.__signature__ = given

        self.assertTrue(hasattr(kp, "__signature__"))
        self.assertEqual(given, inspect.signature(kp))


    def test_derived_signature_is_not_stored(self):
        kp = KosPartial(_pyadd, 1)
        inspect.signature(kp)
        self.assertEqual({}, kp.__dict__)


    def test_assigned_signature_survives_pickle(self):
        kp = KosPartial(_pyadd, 1)
        given = inspect.signature(_pyadd)
        kp.__signature__ = given

        restored = pickle.loads(pickle.dumps(kp))
        self.assertEqual(given, inspect.signature(restored))


    def test_type_has_no_signature_attribute(self):
        self.assertFalse(hasattr(KosPartial, "__signature__"))
        self.assertNotIn("__signature__", vars(KosPartial))


    def test_subclass_instance_reports_signature(self):
        class Narrowed(KosPartial):
            pass

        kp = Narrowed(_pyadd, 1)
        self.assertFalse(hasattr(Narrowed, "__signature__"))
        self.assertEqual("(b)", str(inspect.signature(kp)))


    def test_over_callable_with_no_signature(self):
        kp = KosPartial(Unsigned(), 1)
        self.assertFalse(hasattr(kp, "__signature__"))
        self.assert_signature_of_callable_without_one(kp)


class TestKosPartialSubclassDispatch(unittest.TestCase):
    """
    Calling a heap subclass of KosPartial from koskari bytecode honours a
    __call__ the subclass defines, and uses the partial's own dispatch
    when it defines none
    """

    def test_python_call_override_runs(self):
        """
        A Python __call__ on a subclass runs in place of the partial's
        """

        class Marked(KosPartial):
            def __call__(self, *args, **kwargs):
                return ("marker", args, kwargs)

        kp = Marked(_make_concat_fn(), "A")
        self.assertEqual(
            _call_through_bytecode(kp, "B"),
            ("marker", ("B",), {}))
        self.assertEqual(
            _call_names_through_bytecode(kp, (), ("b",), ("B",)),
            ("marker", (), {"b": "B"}))


    def test_subclass_without_call_behaves_as_partial(self):
        """
        A subclass defining no __call__ merges bound and call-site args as
        the base partial does
        """

        class Plain(KosPartial):
            pass

        kp = Plain(_make_concat_fn(), "A")
        self.assertEqual(_call_through_bytecode(kp, "B"), "AB")
        self.assertEqual(
            _call_names_through_bytecode(kp, (), ("b",), ("B",)),
            "AB")


    def test_assigned_call_then_deleted(self):
        """
        A __call__ assigned on a subclass after an instance exists is
        honoured on the next call; deleting it returns the instance to
        the partial's own dispatch
        """

        class Later(KosPartial):
            pass

        kp = Later(_make_concat_fn(), "A")
        self.assertEqual(_call_through_bytecode(kp, "B"), "AB")

        Later.__call__ = lambda self, *args: ("marker", args)
        self.assertEqual(_call_through_bytecode(kp, "B"), ("marker", ("B",)))

        del Later.__call__
        self.assertEqual(_call_through_bytecode(kp, "B"), "AB")


    def test_demand_over_python_call_override(self):
        """
        demand over a subclass instance with a Python __call__ calls it
        as a plain Python callable and returns its value
        """

        class Marked(KosPartial):
            def __call__(self, *args):
                return ("marker", args)

        wrapped = demand(Marked(_make_concat_fn(), "A"))
        self.assertEqual(wrapped("B"), ("marker", ("B",)))


    def test_type_predicate_through_bytecode(self):
        """
        A koskari.types predicate answers when called from bytecode
        """

        self.assertIs(_call_through_bytecode(is_symbol, symbol("x")), True)
        self.assertIs(_call_through_bytecode(is_symbol, "x"), False)


class TestKosPartialSubclassLateCall(unittest.TestCase):
    """
    A __call__ that reaches a heap subclass of KosPartial after the
    class is built, through a base rather than the class itself, is
    the one a call from koskari bytecode runs
    """

    def test_call_assigned_on_mixin(self):
        """
        A __call__ assigned on a plain mixin base is honoured on the
        next call; deleting it returns the instance to the partial's
        own dispatch
        """

        class Mixin:
            pass

        class Order(Mixin, KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        self.assertEqual(_call_through_bytecode(kp, "beer"), "pizzabeer")

        Mixin.__call__ = lambda self, *args: ("tacos", args)
        self.assertEqual(kp("beer"), ("tacos", ("beer",)))
        self.assertEqual(
            _call_through_bytecode(kp, "beer"), ("tacos", ("beer",)))
        self.assertEqual(
            _call_names_through_bytecode(kp, ("beer",), (), ()),
            ("tacos", ("beer",)))

        del Mixin.__call__
        self.assertEqual(_call_through_bytecode(kp, "beer"), "pizzabeer")


    def test_call_assigned_on_mixin_reaches_grandchild(self):
        """
        A __call__ assigned on a plain mixin base is honoured by a
        class two levels below it
        """

        class Mixin:
            pass

        class Order(Mixin, KosPartial):
            pass

        class Special(Order):
            pass

        kp = Special(_make_concat_fn(), "pizza")
        Mixin.__call__ = lambda self, *args: ("tacos", args)
        self.assertEqual(
            _call_through_bytecode(kp, "beer"), ("tacos", ("beer",)))


    def test_bases_gain_mixin_with_call(self):
        """
        Assigning __bases__ to bring in a mixin defining __call__ is
        honoured on the next call, and assigning it away again returns
        the instance to the partial's own dispatch
        """

        class Mixin:
            def __call__(self, *args):
                return ("tacos", args)

        class Order(KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        Order.__bases__ = (Mixin, KosPartial)
        self.assertEqual(kp("beer"), ("tacos", ("beer",)))
        self.assertEqual(
            _call_through_bytecode(kp, "beer"), ("tacos", ("beer",)))

        Order.__bases__ = (KosPartial,)
        self.assertEqual(_call_through_bytecode(kp, "beer"), "pizzabeer")


    def test_bases_gain_subclass_with_call(self):
        """
        Assigning __bases__ to a KosPartial subclass that defines
        __call__ is honoured on the next call
        """

        class Marked(KosPartial):
            def __call__(self, *args):
                return ("tacos", args)

        class Order(KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        Order.__bases__ = (Marked,)
        self.assertEqual(
            _call_through_bytecode(kp, "beer"), ("tacos", ("beer",)))


    def test_mixin_call_deleted(self):
        """
        Deleting the __call__ a mixin had when the class was built
        returns the instance to the partial's own dispatch
        """

        class Mixin:
            def __call__(self, *args):
                return ("tacos", args)

        class Order(Mixin, KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        self.assertEqual(
            _call_through_bytecode(kp, "beer"), ("tacos", ("beer",)))

        del Mixin.__call__
        self.assertEqual(_call_through_bytecode(kp, "beer"), "pizzabeer")


    def test_bases_lose_mixin_with_call(self):
        """
        Assigning __bases__ to drop the mixin whose __call__ the class
        was built with returns the instance to the partial's own
        dispatch
        """

        class Mixin:
            def __call__(self, *args):
                return ("tacos", args)

        class Order(Mixin, KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        Order.__bases__ = (KosPartial,)
        self.assertEqual(_call_through_bytecode(kp, "beer"), "pizzabeer")


    def test_mixin_behind_the_partial_is_not_reached(self):
        """
        A __call__ assigned on a mixin that follows KosPartial in the
        MRO is shadowed by the partial's own
        """

        class Mixin:
            pass

        class Order(KosPartial, Mixin):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        Mixin.__call__ = lambda self, *args: ("tacos", args)
        self.assertEqual(_call_through_bytecode(kp, "beer"), "pizzabeer")


    def test_koskari_call_assigned_on_mixin(self):
        """
        A koskari function assigned as a mixin's __call__ is the one
        run, with the instance as its first argument
        """

        class Mixin:
            pass

        class Order(Mixin, KosPartial):
            pass

        code, base_ns = build_expr([
            ["VAR", "order"],
            ["RETURN", 1],
        ])
        fspec = FormalsSpec(("self", "order"), None, ())

        kp = Order(_make_concat_fn(), "pizza")
        Mixin.__call__ = code.function(fspec(), base_ns)
        self.assertEqual(_call_through_bytecode(kp, "beer"), "beer")


    def test_demand_after_call_assigned_on_mixin(self):
        """
        demand over an instance calls the __call__ assigned on its
        mixin base
        """

        class Mixin:
            pass

        class Order(Mixin, KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        Mixin.__call__ = lambda self, *args: ("tacos", args)
        self.assertEqual(demand(kp)("beer"), ("tacos", ("beer",)))


    def test_held_by_map_before_call_assigned_on_mixin(self):
        """
        A map that took the instance before its mixin base gained a
        __call__ runs that __call__ for each element
        """

        class Mixin:
            pass

        class Order(Mixin, KosPartial):
            pass

        kp = Order(_make_concat_fn(), "pizza")
        held = KosMap(kp, ["beer", "tacos"])
        Mixin.__call__ = lambda self, *args: ("tacos", args)
        self.assertEqual(
            list(held), [("tacos", ("beer",)), ("tacos", ("tacos",))])


def _swapped(*a, **k):
    return a, k


class Swapper:
    """
    An element whose repr replaces the holding partial's args and
    keywords through __setstate__ while the partial's own repr is still
    rendering them, then churns the allocator so a released tuple or
    dict is reused. The first element rendered does the swap; the rest
    only render, since the fields are already gone
    """

    def __init__(self, holder, mode):
        self.holder = holder
        self.mode = mode

    def __repr__(self):
        p = self.holder[0]
        if p is None:
            return "swapped"
        self.holder[0] = None
        if self.mode == "args":
            p.__setstate__((_swapped, (), None, None))
        else:
            p.__setstate__((_swapped, (), {}, None))
        gc.collect()
        junk = [object() for _ in range(10000)]
        del junk
        return "swapped"


class TestReprAcrossSetstate(unittest.TestCase):
    """
    repr and __kos_repr__ render the func, args and keywords the partial
    held when they began, so a __setstate__ from an element's repr
    cannot release what they are still reading
    """

    def partial(self, mode):
        holder = [None]
        if mode == "args":
            p = KosPartial(_swapped, Swapper(holder, mode),
                           *[object() for _ in range(2000)])
        else:
            p = KosPartial(_swapped, **{
                f"k{i}": Swapper(holder, mode) for i in range(2000)})
        holder[0] = p
        return p

    def test_repr_survives_setstate_from_element(self):
        for mode in ("args", "keywords"):
            with self.subTest(mode=mode):
                p = self.partial(mode)
                r = repr(p)
                self.assertIn("swapped", r)
                self.assertEqual(p.args, ())

    def test_kos_repr_survives_setstate_from_element(self):
        for mode in ("args", "keywords"):
            with self.subTest(mode=mode):
                p = self.partial(mode)
                r = p.__kos_repr__()
                self.assertIn("swapped", r)
                self.assertEqual(p.args, ())


def topping(n):
    """
    A keyword name built at run time, so that the dict holding it as a
    key owns its only reference
    """

    return f"pizza_{n:040d}"


class Emptier:
    """
    An element whose repr empties the keywords dict that holds it, then
    allocates strings the size of a topping so that a released key is
    handed out again
    """

    def __init__(self):
        self.keywords = None
        self.churn = None


    def __repr__(self):
        self.keywords.clear()
        self.churn = [f"tacos_{n:040d}" for n in range(2000)]
        return "<emptied>"


def emptier_in_slice():
    """
    An Emptier and a slice that starts with it. The slice's stop tells
    from its repr whether it had been released by then, which it is
    once nothing holds the slice

    :return: the Emptier and the slice
    """

    released = []

    class Stop:
        def __del__(self):
            released.append(True)


        def __repr__(self):
            return "<released>" if released else "<held>"

    emptier = Emptier()
    return emptier, slice(emptier, Stop())


class TestReprAcrossKeywordsChange(unittest.TestCase):
    """
    repr and __kos_repr__ hold each keyword's name and value while the
    value renders, so a value's repr that empties the partial's keywords
    cannot release what they are still reading
    """

    def test_repr_holds_name_across_value(self):
        emptier = Emptier()
        p = KosPartial(_swapped, **{topping(1): emptier})
        emptier.keywords = p.keywords
        self.assertEqual(
            repr(p), f"partial({_swapped!r}, {topping(1)}=<emptied>)")
        self.assertEqual(p.keywords, {})


    def test_repr_holds_value_across_its_own_repr(self):
        emptier, bound = emptier_in_slice()
        p = KosPartial(_swapped, beer=bound)
        del bound
        emptier.keywords = p.keywords
        self.assertEqual(
            repr(p),
            f"partial({_swapped!r}, beer=slice(<emptied>, <held>, None))")


    def test_kos_repr_holds_value_across_its_own_repr(self):
        emptier, bound = emptier_in_slice()
        p = KosPartial(_swapped, beer=bound)
        del bound
        emptier.keywords = p.keywords
        self.assertEqual(
            p.__kos_repr__(),
            f"(partial {_swapped!r} beer: slice(<emptied>, <held>, None))")


    def test_kos_repr_of_name_that_is_no_str(self):
        p = KosPartial(_swapped, pizza=1)
        p.keywords[2] = "beer"
        self.assertEqual(
            p.__kos_repr__(), f'(partial {_swapped!r} pizza: 1 2: "beer")')


# The end.
