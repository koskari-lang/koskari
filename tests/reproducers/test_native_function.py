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
Native functions and methods of the runtime, called from both sides

The iteration verbs, apply and the methods of the iterator over a
generator are native functions. Called from Koskari as values, through
apply, through a partial or in tail position, each runs on the calling
evaluator; called from Python each gives the same answer.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import copy
import inspect
import pickle
import sys
import unittest

import pytest

import koskari.builtins
from koskari import lib
from koskari.lib import demand, demand_call
from koskari.module import load_module_source_async, new_module

from tests import needs_native_stack


pytestmark = pytest.mark.phase_reproducers


SRC = """
import-from functools partial

def echo []:
    var got (yield 1)
    var got (yield (+ got 10))
    (yield (+ got 20))

def guarded [log]:
    try:
        (yield 1)
        (yield 2)
    except [ValueError]:
        (log.append "caught")
        (yield 99)
    finally:
        (log.append "closed")

def count_down [n]:
    if (== n 0):
        "done"
    else:
        (apply count_down #[(- n 1)])

def call_with [f args]:
    (apply f args)

def tail_call [f it]:
    (f it)

def as_values []:
    var nxt iter-next
    var snd iter-send
    var g (echo)
    var first (nxt g)
    var second (snd g 5)
    var third (call_with iter-send #[g 7])
    var last (nxt g "end")
    #[first second third last]

def in_tail []:
    var it (iter #[1 2])
    #[(tail_call iter-next it) (tail_call iter-next it)]

def with_default []:
    var it (iter #[])
    (iter-next it "none")

def through_partial []:
    var g (echo)
    var send_five (partial iter-send g 5)
    (iter-next g)
    (send_five)

def thrown [log]:
    var thr iter-throw
    var cls iter-close
    var g (guarded log)
    var first (iter-next g)
    var answer (thr g (ValueError "boom"))
    (cls g)
    #[first answer]

def method_values [it]:
    var send it.send
    var first (it.__next__)
    var second (send 5)
    #[first second]

def unbound_send [cls subject]:
    (cls.send subject 1)

def too_few []:
    var snd iter-send
    (snd (echo))

def with_keyword []:
    var snd iter-send
    (snd (echo) value: 2)

def next_named_default []:
    var nxt iter-next
    var it (iter #[1])
    #[(nxt it default: "end") (nxt it default: "end") (nxt it "end")]

def next_default_twice []:
    var nxt iter-next
    (nxt (iter #[1]) 2 default: 3)

def next_unknown_keyword []:
    var nxt iter-next
    (nxt (iter #[1]) fallback: 2)

def next_named_through_apply []:
    (apply iter-next #[(iter #[])] (dict default: "empty"))

def apply_named []:
    #[(apply max args: #[1 3 2]) (apply func: dict kwargs: (dict a: 1))]

def apply_unknown_keyword []:
    (apply max nope: 1)

def apply_nothing []:
    (apply)

def star_keyword_not_str []:
    var nxt iter-next
    (nxt (iter #[]) **: (dict #[#[1.5 2]]))

def apply_keyword_not_str []:
    (apply iter-next #[(iter #[])] (dict #[#[1.5 2]]))

def demand_apply_keyword_not_str []:
    (demand-apply iter-next #((iter #[])) (dict #[#[1.5 2]]))

def keywords_of [*: args **: kw]:
    kw

def one_arg []:
    (yield 1)

def apply_keywords [kw]:
    (apply keywords_of #[1] kw)

def apply_keywords_collected [kw]:
    (apply keywords_of (one_arg) kw)

def demand_apply_keywords [kw]:
    (demand-apply keywords_of #(1) kw)

def iter_as_value []:
    var acquire iter
    var a (acquire #[1 2])
    var b (call_with iter #[#[5 6]])
    #[(iter-next a) (iter-next b) (iter-next a)]

def iter_in_tail []:
    (iter-next (tail_call iter #[3]))

def iter_through_partial []:
    var acquire (partial iter #[7])
    (iter-next (acquire))

def iter_of_generator []:
    var acquire iter
    var g (echo)
    #[g (acquire g)]

def iter_too_many []:
    var acquire iter
    (acquire #[1] #[2])

def iter_with_keyword []:
    var acquire iter
    (acquire iterable: #[1])
"""


class RelayedKeywords(dict):
    """
    A dict subclass whose items are not in the dict's own storage
    """

    def __iter__(self):
        return iter(["a"])


    def keys(self):
        return ["a"]


    def __getitem__(self, key):
        return 1


    def __len__(self):
        return 1


async def load():
    module = new_module("native_function")
    vars(module)["__file__"] = "<native_function>"
    await load_module_source_async(module, SRC)
    return vars(module)


class TestNativeFromKoskari(unittest.IsolatedAsyncioTestCase):

    async def test_verbs_as_values(self):
        mod = await load()
        self.assertEqual(list(demand_call(mod["as_values"])),
                         [1, 15, 27, "end"])

    async def test_verb_in_tail_position(self):
        mod = await load()
        self.assertEqual(list(demand_call(mod["in_tail"])), [1, 2])

    async def test_next_default(self):
        mod = await load()
        self.assertEqual(demand_call(mod["with_default"]), "none")

    async def test_verb_through_partial(self):
        mod = await load()
        self.assertEqual(demand_call(mod["through_partial"]), 15)

    async def test_throw_and_close(self):
        mod = await load()
        log = []
        self.assertEqual(list(demand_call(mod["thrown"], log)), [1, 99])
        self.assertEqual(log, ["caught", "closed"])

    async def test_apply_in_tail_position_keeps_the_chain_flat(self):
        mod = await load()
        self.assertEqual(demand_call(mod["count_down"], 200000), "done")

    async def test_awaited_from_python(self):
        mod = await load()
        self.assertEqual(list(await mod["as_values"]()), [1, 15, 27, "end"])

    async def test_apply_takes_named_arguments(self):
        mod = await load()
        self.assertEqual(list(demand_call(mod["apply_named"])),
                         [3, {"a": 1}])
        with self.assertRaisesRegex(TypeError, "unexpected keyword"):
            demand_call(mod["apply_unknown_keyword"])
        with self.assertRaisesRegex(TypeError, "missing positional"):
            demand_call(mod["apply_nothing"])

    async def test_methods_as_values(self):
        mod = await load()
        it = iter(mod["echo"]())
        self.assertEqual(list(demand_call(mod["method_values"], it)),
                         [1, 15])

    async def test_method_checks_its_receiver(self):
        mod = await load()
        cls = type(iter(mod["echo"]()))
        with self.assertRaisesRegex(TypeError, "does not apply"):
            demand_call(mod["unbound_send"], cls, object())

    async def test_arity_is_checked(self):
        mod = await load()
        with self.assertRaisesRegex(TypeError, "exactly 1 argument"):
            demand_call(mod["too_few"])

    async def test_keywords_are_refused(self):
        mod = await load()
        with self.assertRaisesRegex(TypeError, "no keyword arguments"):
            demand_call(mod["with_keyword"])

    async def test_next_default_by_name(self):
        mod = await load()
        self.assertEqual(list(demand_call(mod["next_named_default"])),
                         [1, "end", "end"])
        self.assertEqual(list(await mod["next_named_default"]()),
                         [1, "end", "end"])

    async def test_next_default_by_name_through_apply(self):
        mod = await load()
        self.assertEqual(
            demand_call(mod["next_named_through_apply"]), "empty")

    async def test_next_default_given_twice(self):
        mod = await load()
        with self.assertRaisesRegex(TypeError, "multiple values"):
            demand_call(mod["next_default_twice"])

    async def test_keyword_that_is_not_a_str_is_refused(self):
        mod = await load()
        for name in ("star_keyword_not_str", "apply_keyword_not_str",
                     "demand_apply_keyword_not_str"):
            with self.subTest(name=name):
                with self.assertRaisesRegex(
                        TypeError, "keywords must be strings"):
                    demand_call(mod[name])

    async def test_keywords_of_a_dict_subclass_are_read_as_it_gives_them(self):
        # a subclass that keeps its items outside the dict's own
        # storage is read through its methods, as python's ** reads it
        mod = await load()
        for name in ("apply_keywords", "apply_keywords_collected",
                     "demand_apply_keywords"):
            with self.subTest(name=name):
                self.assertEqual(
                    dict(demand_call(mod[name], RelayedKeywords())),
                    {"a": 1})
                self.assertEqual(
                    dict(demand_call(mod[name], {"b": 2})), {"b": 2})

    async def test_next_unknown_keyword(self):
        mod = await load()
        with self.assertRaisesRegex(TypeError, "unexpected keyword"):
            demand_call(mod["next_unknown_keyword"])

    async def test_iter_as_a_value(self):
        mod = await load()
        self.assertEqual(list(demand_call(mod["iter_as_value"])), [1, 5, 2])
        self.assertEqual(list(await mod["iter_as_value"]()), [1, 5, 2])

    async def test_iter_in_tail_position(self):
        mod = await load()
        self.assertEqual(demand_call(mod["iter_in_tail"]), 3)

    async def test_iter_through_partial(self):
        mod = await load()
        self.assertEqual(demand_call(mod["iter_through_partial"]), 7)

    async def test_iter_hands_a_generator_back(self):
        mod = await load()
        gen, acquired = await mod["iter_of_generator"]()
        self.assertIs(acquired, gen)

    async def test_iter_arity_is_checked(self):
        mod = await load()
        with self.assertRaisesRegex(TypeError, r"iter\(\) takes"):
            demand_call(mod["iter_too_many"])

    async def test_iter_refuses_keywords(self):
        mod = await load()
        with self.assertRaisesRegex(TypeError, "no keyword arguments"):
            demand_call(mod["iter_with_keyword"])


class TestNativeFromPython(unittest.IsolatedAsyncioTestCase):

    def test_next_on_a_python_iterator(self):
        it = iter([1, 2])
        self.assertEqual(lib.iter_next(it), 1)
        self.assertEqual(lib.iter_next(it, "none"), 2)
        self.assertEqual(lib.iter_next(it, "none"), "none")
        with self.assertRaises(StopIteration):
            lib.iter_next(it)

    async def test_verbs_on_a_generator(self):
        mod = await load()
        gen = mod["echo"]()
        self.assertEqual(lib.iter_next(gen), 1)
        self.assertEqual(lib.iter_send(gen, 5), 15)
        self.assertEqual(lib.iter_send(gen, 7), 27)
        self.assertEqual(lib.iter_next(gen, "end"), "end")

    async def test_throw_and_close(self):
        mod = await load()
        log = []
        gen = mod["guarded"](log)
        self.assertEqual(lib.iter_next(gen), 1)
        self.assertEqual(lib.iter_throw(gen, ValueError("boom")), 99)
        self.assertIsNone(lib.iter_close(gen))
        self.assertEqual(log, ["caught", "closed"])

    async def test_methods_of_the_iterator(self):
        mod = await load()
        it = iter(mod["echo"]())
        self.assertEqual(it.__next__(), 1)
        self.assertEqual(it.send(5), 15)
        send = it.send
        self.assertEqual(send(7), 27)
        self.assertIsNone(it.close())

    async def test_method_checks_its_receiver(self):
        mod = await load()
        cls = type(iter(mod["echo"]()))
        with self.assertRaisesRegex(TypeError, "does not apply"):
            cls.send(object(), 1)

    def test_arity_is_checked(self):
        with self.assertRaisesRegex(TypeError, "exactly 1 argument"):
            lib.iter_send(iter([]))
        with self.assertRaisesRegex(TypeError, "needs an argument"):
            lib.iter_next()

    def test_keywords_are_refused(self):
        with self.assertRaisesRegex(TypeError, "no keyword arguments"):
            lib.iter_send(iter([1]), value=2)

    def test_next_default_by_name(self):
        it = iter([1])
        self.assertEqual(lib.iter_next(it, default=2), 1)
        self.assertEqual(lib.iter_next(it, default=2), 2)
        self.assertEqual(lib.iter_next(it, 3), 3)
        self.assertIsNone(lib.iter_next(it, default=None))
        with self.assertRaisesRegex(TypeError, "multiple values"):
            lib.iter_next(it, 2, default=3)
        with self.assertRaisesRegex(TypeError, "unexpected keyword"):
            lib.iter_next(it, fallback=3)

    def test_iter_on_a_python_iterable(self):
        it = lib.iter([1, 2])
        self.assertEqual(next(it), 1)
        self.assertIs(lib.iter(it), it)
        with self.assertRaises(TypeError):
            lib.iter(5)
        with self.assertRaises(TypeError):
            lib.iter()
        with self.assertRaisesRegex(TypeError, "no keyword arguments"):
            lib.iter(iterable=[1])

    async def test_iter_on_a_generator(self):
        mod = await load()
        gen = mod["echo"]()
        self.assertIs(lib.iter(gen), gen)

    def test_functions_copy_and_pickle_as_globals(self):
        natives = [obj for obj in vars(lib).values()
                   if type(obj).__name__ == "NativeFunction"]
        self.assertIn(lib.iter_next, natives)
        self.assertIn(lib.apply, natives)
        for fn in natives:
            with self.subTest(fn=fn):
                self.assertEqual(fn.__module__, "koskari.lib")
                self.assertIs(copy.copy(fn), fn)
                self.assertIs(copy.deepcopy(fn), fn)
                self.assertIs(pickle.loads(pickle.dumps(fn)), fn)


    def test_functions_have_a_qualname(self):
        for fn in (lib.iter_next, lib.apply):
            with self.subTest(fn=fn):
                self.assertEqual(fn.__qualname__, fn.__name__)


    async def test_methods_copy_as_themselves(self):
        mod = await load()
        made = mod["echo"]()
        for owner in (type(iter(made)), lib.Generator):
            for name in ("send", "throw", "close"):
                method = getattr(owner, name)
                with self.subTest(method=method):
                    self.assertIs(method.__objclass__, owner)
                    self.assertEqual(method.__module__, "koskari.lib")
                    self.assertIs(copy.copy(method), method)
                    self.assertIs(copy.deepcopy(method), method)


    def test_a_method_of_an_exported_type_pickles(self):
        send = lib.Generator.send
        for proto in range(pickle.HIGHEST_PROTOCOL + 1):
            with self.subTest(proto=proto):
                self.assertIs(pickle.loads(pickle.dumps(send, proto)), send)


    async def test_bound_methods_have_no_signature(self):
        mod = await load()
        bound = demand(mod["echo"])().send
        for name in ("__signature__", "__annotations__"):
            with self.subTest(name=name):
                with self.assertRaises(AttributeError):
                    getattr(bound, name)

        # a callable whose __call__ is native and that has no
        # __signature__: variadic from 3.11, ValueError before
        if sys.version_info >= (3, 11):
            self.assertEqual(
                str(inspect.signature(bound)), "(*args, **kwargs)")
        else:
            with self.assertRaises(ValueError):
                inspect.signature(bound)


    def test_a_structure_holding_next_deep_copies(self):
        step = vars(koskari.builtins)["next"]
        held = {"step": step, "others": [vars(koskari.builtins)["iter"]]}
        copied = copy.deepcopy(held)
        self.assertIs(copied["step"], step)
        self.assertIs(copied["others"][0], held["others"][0])


    def test_keyword_that_is_not_a_str_is_refused(self):
        for call in (lib.apply, lib.demand_apply):
            with self.subTest(call=call):
                with self.assertRaisesRegex(
                        TypeError, "keywords must be strings"):
                    call(lib.iter_next, (iter([]),), {1.5: 2})

    def test_apply_takes_named_arguments(self):
        self.assertEqual(lib.apply(max, args=(1, 3, 2)), 3)
        self.assertEqual(lib.apply(func=dict, kwargs={"a": 1}), {"a": 1})
        with self.assertRaisesRegex(TypeError, "unexpected keyword"):
            lib.apply(max, nope=1)

DEMAND_SRC = """
def add [a b: 10]:
    (+ a b)

def count_down [n]:
    if (== n 0):
        "done"
    else:
        (demand-call count_down (- n 1))

def nested [n]:
    if (== n 0):
        0
    else:
        (+ 1 (demand-call nested (- n 1)))

def called []:
    #[(demand-call add 1) (demand-call add 1 b: 2)]

def applied []:
    #[(demand-apply add #(1)) (demand-apply add #(1) (dict b: 2))]

def applied_by_name []:
    (demand-apply add args: #(1) kwargs: (dict b: 2))

def suspends [awaitable]:
    (await awaitable)

def denied [awaitable]:
    (demand-call suspends awaitable)

def as_value []:
    var dc demand-call
    (dc add 3 4)

def bad_args []:
    (demand-apply add #[1])
"""


class Suspend:
    def __await__(self):
        yield "suspended"


async def load_demand():
    module = new_module("native_demand")
    vars(module)["__file__"] = "<native_demand>"
    await load_module_source_async(module, DEMAND_SRC)
    return vars(module)


class TestDemandCallFromKoskari(unittest.IsolatedAsyncioTestCase):

    async def test_call_with_positionals_and_keywords(self):
        mod = await load_demand()
        self.assertEqual(list(await mod["called"]()), [11, 3])

    async def test_apply_with_a_tuple_and_a_dict(self):
        mod = await load_demand()
        self.assertEqual(list(await mod["applied"]()), [11, 3])
        self.assertEqual(await mod["applied_by_name"](), 3)

    async def test_as_a_value(self):
        mod = await load_demand()
        self.assertEqual(await mod["as_value"](), 7)

    async def test_tail_position_keeps_the_chain_flat(self):
        mod = await load_demand()
        self.assertEqual(await mod["count_down"](200000), "done")

    @needs_native_stack
    async def test_nested_calls_stay_on_one_evaluator(self):
        mod = await load_demand()
        self.assertEqual(await mod["nested"](5000), 5000)

    async def test_suspension_is_denied(self):
        mod = await load_demand()
        with self.assertRaises(lib.KoskariSyncViolation):
            await mod["denied"](Suspend())

    async def test_apply_checks_its_arguments(self):
        mod = await load_demand()
        with self.assertRaisesRegex(TypeError, "args must be a tuple"):
            await mod["bad_args"]()


class TestDemandCallFromPython(unittest.IsolatedAsyncioTestCase):

    async def test_call(self):
        mod = await load_demand()
        self.assertEqual(lib.demand_call(mod["add"], 1), 11)
        self.assertEqual(lib.demand_call(mod["add"], 1, b=2), 3)
        self.assertEqual(lib.demand_call(max, 1, 2), 2)
        with self.assertRaisesRegex(TypeError, "at least 1 argument"):
            lib.demand_call()

    async def test_apply(self):
        mod = await load_demand()
        self.assertEqual(lib.demand_apply(mod["add"], (1,)), 11)
        self.assertEqual(lib.demand_apply(mod["add"], (1,), {"b": 2}), 3)
        self.assertEqual(
            lib.demand_apply(callable=mod["add"], args=(1,), kwargs=None),
            11)
        with self.assertRaisesRegex(TypeError, "args must be a tuple"):
            lib.demand_apply(mod["add"], [1])
        with self.assertRaisesRegex(TypeError, "kwargs must be a dict"):
            lib.demand_apply(mod["add"], (1,), 5)

    async def test_suspension_is_denied(self):
        mod = await load_demand()
        with self.assertRaises(lib.KoskariSyncViolation):
            lib.demand_call(mod["suspends"], Suspend())

    def test_both_names_are_the_same_object(self):
        self.assertIs(vars(lib)["demand-call"], lib.demand_call)
        self.assertIs(vars(lib)["demand-apply"], lib.demand_apply)


# The end.
