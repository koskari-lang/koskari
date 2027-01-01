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
tests.reproducers.test_mark_hygiene

Hygiene by marks: a name a template introduces is resolved by the
compiler under its marked spelling, so it binds and resolves apart
from a use-site name spelled the same, through nested macros, quote,
procedural arms, recursion, and macro-generating macros

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import inspect
import unittest
from unittest import mock

import pytest

from koskari.compile.specials import lambda_
from koskari.exceptions import CompilerError, SyntaxMatchError
from koskari.hygiene import HygieneFunctionSpec
from koskari.lib import FunctionSpec, keyword, symbol
from koskari.module import load_module_source_async, new_module
from koskari.types import strip_mark, unpack


pytestmark = pytest.mark.phase_reproducers


async def load(name, src):
    module = new_module(name)
    vars(module)["__file__"] = f"<{name}>"
    await load_module_source_async(module, src)
    return vars(module)


class TestNestedMacroBinder(unittest.IsolatedAsyncioTestCase):
    """
    A binder a template writes through a nested macro stays the
    template's own: the use-site name it shadows is not captured
    """

    SRC = """
(define-syntax each-body
  (syntax-rules []
    [(each-body seq body) (list-each [x seq] body)]))

(define-syntax each-double
  (syntax-rules []
    [(each-double seq) (list-each [x seq] (* x 2))]))

(var x 100)
(var captured (each-body #[1 2 3] x))
(var doubled (each-double #[1 2 3]))
"""

    async def test_use_site_name_is_not_captured(self):
        ns = await load("mh_nested", self.SRC)
        self.assertEqual(list(ns["captured"]), [100, 100, 100])


    async def test_template_binder_still_binds_in_template(self):
        ns = await load("mh_nested_own", self.SRC)
        self.assertEqual(list(ns["doubled"]), [2, 4, 6])


class TestQuoteStripsMarks(unittest.IsolatedAsyncioTestCase):

    SRC = """
(define-syntax quoted-binder
  (syntax-rules []
    [(quoted-binder) (let [[t 1]] (cons t (quote (t)) nil))]))

(var result (quoted-binder))
"""

    async def test_quoted_symbol_is_bare(self):
        ns = await load("mh_quote", self.SRC)
        value, quoted = list(unpack(ns["result"]))
        self.assertEqual(value, 1)
        sym = list(unpack(quoted))[0]
        self.assertIs(type(sym), symbol)
        self.assertIs(sym, symbol("t"))


class TestQuasiquoteStripsMarks(unittest.IsolatedAsyncioTestCase):
    """
    A symbol a template writes inside a quasiquote is data: the runtime
    value is the plain interned symbol by exact type, since a gensym
    would print the same spelling
    """

    SRC = """
(define-syntax tagged
  (syntax-rules []
    [(tagged v) `(tag ,v)]))

(var result (tagged 5))
"""

    async def test_quasiquoted_symbol_is_bare(self):
        ns = await load("mh_quasiquote", self.SRC)
        head, value = list(unpack(ns["result"]))
        self.assertIs(type(head), symbol)
        self.assertIs(head, symbol("tag"))
        self.assertEqual(value, 5)


class TestByRefKeywordFormalInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A by-ref keyword formal a template writes binds under the name the
    caller writes, so the caller can pass a cell for it by that name
    """

    SRC = """
(define-syntax mk-fill
  (syntax-rules []
    [(mk-fill name) (define [name &out: 99] out)]))

(mk-fill fill)
(var mine)
(fill out: &mine)
(var filled mine)
"""

    async def test_caller_name_is_bare(self):
        ns = await load("mh_byref_keyword", self.SRC)
        self.assertEqual(ns["filled"], 99)
        self.assertEqual(ns["fill"].formals.kwd, ("out",))
        self.assertEqual(ns["fill"].formals.by_refs, ("out",))


class TestByRefKeywordOnlyFormalInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A keyword-only by-ref formal a macro writes as the symbol &out is
    passed by its plain name
    """

    SRC = """
(define-syntax mk-store
  (macro-rules []
    [(mk-store) `(lambda [*: rest ,(symbol "&out")] (set! out 5))]))

(var store (mk-store))
(var mine 0)
(store out: &mine)
"""

    async def test_caller_name_is_bare(self):
        ns = await load("mh_byref_kwonly", self.SRC)
        self.assertEqual(ns["mine"], 5)
        self.assertEqual(ns["store"].formals.kwd_only, ("out",))
        self.assertEqual(ns["store"].formals.by_refs, ("out",))


class TestTemplateFormalNames(unittest.IsolatedAsyncioTestCase):
    """
    A function a template writes is called and described by the plain
    names of its formals
    """

    SRC = """
(define-syntax mk-add
  (syntax-rules []
    [(mk-add) (lambda [a b] (+ a b))]))

(define-syntax mk-order
  (syntax-rules []
    [(mk-order) (lambda [n (slices 7)] (+ n slices))]))

(define-syntax mk-bump
  (syntax-rules []
    [(mk-bump) (lambda [&acc] (set! acc (+ acc 1)))]))

(var add (mk-add))
(var by-name (add a: 1 b: 2))

(var order (mk-order))
(var defaulted (order 1))
(var given (order 1 slices: 2))

(var bump (mk-bump))
(var total 1)
(bump &total)
"""

    async def test_positional_formals(self):
        ns = await load("mh_formal_names", self.SRC)
        self.assertEqual(ns["by-name"], 3)
        self.assertEqual(ns["add"].formals.pos, ("a", "b"))
        self.assertEqual(
            list(inspect.signature(ns["add"]).parameters), ["a", "b"])


    async def test_defaulted_formal(self):
        ns = await load("mh_formal_default", self.SRC)
        self.assertEqual((ns["defaulted"], ns["given"]), (8, 3))
        self.assertEqual(ns["order"].formals.kwd, ("slices",))


    async def test_by_ref_formal(self):
        ns = await load("mh_formal_by_ref", self.SRC)
        self.assertEqual(ns["total"], 2)
        self.assertEqual(ns["bump"].formals.by_refs, ("acc",))


    async def test_one_plain_name_twice(self):
        src = """
(define-syntax mk-pair
  (syntax-rules []
    [(mk-pair name) (lambda [a name] a)]))

(mk-pair a)
"""
        with self.assertRaisesRegex(CompilerError, "duplicate formal 'a'"):
            await load("mh_formal_duplicate", src)


class TestSiblingDefinitions(unittest.IsolatedAsyncioTestCase):
    """
    An introduced closure may reference an introduced definition in
    either order: a function body completes when the fragment enclosing
    it does, when every sibling definition is declared
    """

    GOOD = """
(define-syntax mk-pair
  (syntax-rules []
    [(mk-pair)
     (begin
       (def helper [] 42)
       (def main [] (helper))
       (main))]))

(var answer (mk-pair))
"""

    FORWARD = """
(define-syntax mk-pair
  (syntax-rules []
    [(mk-pair)
     (begin
       (def main [] (helper))
       (def helper [] 42)
       (main))]))

(var answer (mk-pair))
"""

    async def test_definition_before_closure(self):
        ns = await load("mh_sibling_good", self.GOOD)
        self.assertEqual(ns["answer"], 42)


    async def test_definition_after_closure(self):
        ns = await load("mh_sibling_forward", self.FORWARD)
        self.assertEqual(ns["answer"], 42)


class TestClassInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A class a template defines is bound under the template's own mark,
    so the caller's binding of the same name is not captured, and is
    named by the plain name, as a template-defined function is
    """

    SRC = """
(var Widget "use-site")

(syntax make-widget
  (syntax-rules []
    [(make-widget out)
     (begin
       (class Widget []
         (var -'size 3))
       (var out (Widget)))]))

(make-widget made)
"""

    async def test_class_named_by_the_plain_name(self):
        ns = await load("mh_template_class_name", self.SRC)
        cls = type(ns["made"])
        self.assertEqual("Widget", cls.__name__)
        self.assertEqual("Widget", cls.__qualname__)
        self.assertEqual(3, ns["made"].size)


    async def test_caller_binding_not_captured(self):
        ns = await load("mh_template_class_caller", self.SRC)
        self.assertEqual("use-site", ns["Widget"])


class TestNestedClosureOverModuleBinder(unittest.IsolatedAsyncioTestCase):
    """
    A template's module-level definition is visible from a function
    body at any nesting depth, in the same compilation unit as the
    definition
    """

    DEPTH_TWO = """
(define-syntax d2
  (syntax-rules []
    [(d2 getter)
     (begin
       (var secret 11)
       (define [getter] (lambda [] secret)))]))

(d2 gg)
(var answer ((gg)))
"""

    MIXED = """
(define-syntax d2
  (syntax-rules []
    [(d2 getter)
     (begin
       (var secret 11)
       (define [getter] (+ secret ((lambda [] secret)))))]))

(d2 gg)
(var answer (gg))
"""

    async def test_depth_two_reference(self):
        ns = await load("mh_depth_two", self.DEPTH_TWO)
        self.assertEqual(ns["answer"], 11)


    async def test_depth_one_and_two_in_one_expansion(self):
        ns = await load("mh_depth_mixed", self.MIXED)
        self.assertEqual(ns["answer"], 22)


class TestMutualRecursionInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    labels and letrec expand to sibling definitions whose bodies name
    each other; a template that writes them must compile
    """

    SRC = """
(define-syntax parity
  (syntax-rules []
    [(parity n)
     (labels [[ev [k] (if (== k 0) True (od (- k 1)))]
              [od [k] (if (== k 0) False (ev (- k 1)))]]
       (ev n))]))

(define-syntax parity-rec
  (syntax-rules []
    [(parity-rec n)
     (letrec [[ev (lambda [k] (if (== k 0) True (od (- k 1))))]
              [od (lambda [k] (if (== k 0) False (ev (- k 1))))]]
       (ev n))]))

(var four (parity 4))
(var five (parity 5))
(var four-rec (parity-rec 4))
(var five-rec (parity-rec 5))
"""

    async def test_labels_in_template(self):
        ns = await load("mh_labels", self.SRC)
        self.assertTrue(ns["four"])
        self.assertFalse(ns["five"])


    async def test_letrec_in_template(self):
        ns = await load("mh_letrec", self.SRC)
        self.assertTrue(ns["four-rec"])
        self.assertFalse(ns["five-rec"])


class TestFreeReferenceBesideSiblingScope(unittest.IsolatedAsyncioTestCase):
    """
    A free template reference falls back to the use-site name even when
    a sibling scope in the same expansion bound the same spelling
    """

    SRC = """
(var tmp 100)

(define-syntax peek
  (syntax-rules []
    [(peek) (begin (let [[tmp 1]] tmp) tmp)]))

(define-syntax peek-lambda
  (syntax-rules []
    [(peek-lambda) (begin ((lambda [] (let [[tmp 1]] tmp))) ((lambda [] tmp)))]))

(var after-let (peek))
(var after-lambda (peek-lambda))
"""

    async def test_reference_after_sibling_let(self):
        ns = await load("mh_sibling_scope", self.SRC)
        self.assertEqual(ns["after-let"], 100)


    async def test_reference_in_sibling_lambda(self):
        ns = await load("mh_sibling_lambda", self.SRC)
        self.assertEqual(ns["after-lambda"], 100)


class TestMacroGeneratingMacro(unittest.IsolatedAsyncioTestCase):

    SRC = """
(define-syntax mk-getter
  (syntax-rules []
    [(mk-getter name val)
     (begin
       (var y val)
       (define-syntax name (syntax-rules [] [(name) y])))]))

(var y 100)
(mk-getter get-y 7)
(var got (get-y))
"""

    async def test_inner_template_reaches_outer_binder(self):
        ns = await load("mh_generating", self.SRC)
        self.assertEqual(ns["got"], 7)
        self.assertEqual(ns["y"], 100)


class TestGeneratedLiteral(unittest.IsolatedAsyncioTestCase):
    """
    A syntax-rules literal is named and matched by its bare spelling:
    a literals entry a caller supplies names the occurrence the outer
    template writes in the inner pattern
    """

    SRC = """
(define-syntax defmac
  (syntax-rules []
    [(defmac mname lit)
     (define-syntax mname
       (syntax-rules [lit]
         [(mname a to b) (+ a b)]
         [(mname a b) (* a b)]))]))

(defmac m to)
(var with-literal (m 2 to 3))
(var without-literal (m 2 9))
"""

    MISS = """
(define-syntax defmac
  (syntax-rules []
    [(defmac mname lit)
     (define-syntax mname
       (syntax-rules [lit]
         [(mname a to b) (+ a b)]
         [(mname a b) (* a b)]))]))

(defmac m to)
(var answer (m 2 9 3))
"""

    async def test_literal_arm_matches_the_literal(self):
        ns = await load("mh_generated_literal", self.SRC)
        self.assertEqual(ns["with-literal"], 5)
        self.assertEqual(ns["without-literal"], 18)


    async def test_literal_arm_refuses_a_non_literal(self):
        with self.assertRaises(SyntaxMatchError):
            await load("mh_generated_literal_miss", self.MISS)


class TestProceduralInnerMacro(unittest.IsolatedAsyncioTestCase):
    """
    A procedural macro a template defines builds its output with
    quasiquote-syntax, which keeps the outer template's marks on the
    symbols it wrote, so the output reaches the outer expansion's
    binder. A plain quasiquote is data and projects the marks, so the
    same output resolves at the use site
    """

    SRC = """
(define-syntax mk-getter
  (syntax-rules []
    [(mk-getter name val)
     (begin
       (var secret val)
       (define-syntax name (macro-rules [] [(name) #`secret])))]))

(var secret 100)
(mk-getter get-secret 8)
(var got (get-secret))
"""

    PLAIN = """
(define-syntax mk-getter
  (syntax-rules []
    [(mk-getter name val)
     (begin
       (var secret val)
       (define-syntax name (macro-rules [] [(name) `secret])))]))

(var secret 100)
(mk-getter get-secret 8)
(var got (get-secret))
"""

    async def test_inner_procedural_reaches_outer_binder(self):
        ns = await load("mh_generating_procedural", self.SRC)
        self.assertEqual(ns["got"], 8)
        self.assertEqual(ns["secret"], 100)


    async def test_plain_quasiquote_is_data(self):
        ns = await load("mh_generating_procedural_plain", self.PLAIN)
        self.assertEqual(ns["got"], 100)


class TestProceduralInnerMacroLayout(unittest.IsolatedAsyncioTestCase):
    """
    The layout block forms of the syntax quotes compile and run: a
    quasiquote-syntax block keeps the outer marks and a quote-syntax
    block yields the source it holds
    """

    QUASI = """
define-syntax mk-getter:
  syntax-rules []:
    case (mk-getter name val):
      begin:
        var secret val
        define-syntax name:
          macro-rules []:
            case (name):
              #`begin:
                secret

var secret 100
mk-getter get-secret 8
var got (get-secret)
"""

    QUOTE = """
define-syntax mk-form:
  syntax-rules []:
    case (mk-form name):
      define-syntax name:
        macro-rules []:
          case (name):
            #'begin:
              (+ 1 2)

mk-form three
var got (three)
"""

    async def test_quasiquote_syntax_block(self):
        ns = await load("mh_procedural_layout_quasi", self.QUASI)
        self.assertEqual(ns["got"], 8)
        self.assertEqual(ns["secret"], 100)


    async def test_quote_syntax_block(self):
        ns = await load("mh_procedural_layout_quote", self.QUOTE)
        self.assertEqual(ns["got"], 3)


class TestScopedCaptureUnderQuote(unittest.IsolatedAsyncioTestCase):
    """
    A scoped symbol an outer template hands to an inner macro, which
    quotes it as data, arrives at runtime as the plain symbol
    """

    SRC = """
(define-syntax as-data
  (syntax-rules []
    [(as-data x) (quote (x))]))

(define-syntax outer
  (syntax-rules []
    [(outer) (let [[tmp 1]] (as-data tmp))]))

(var result (outer))
"""

    async def test_captured_scoped_symbol_is_plain_under_quote(self):
        ns = await load("mh_capture_quoted", self.SRC)
        sym = list(unpack(ns["result"]))[0]
        self.assertIs(type(sym), symbol)
        self.assertIs(sym, symbol("tmp"))


class TestProceduralArm(unittest.IsolatedAsyncioTestCase):

    SRC = """
(define-syntax with-tmp
  (macro-rules []
    [(with-tmp expr) `(let [[tmp 1]] (+ tmp ,expr))]))

(var tmp 100)
(var total (with-tmp tmp))
"""

    async def test_spliced_capture_keeps_use_site_binding(self):
        ns = await load("mh_procedural", self.SRC)
        self.assertEqual(ns["total"], 101)


class TestSharedSubformInProceduralArm(unittest.IsolatedAsyncioTestCase):
    """
    A procedural arm may build one sub-form and place it at more than
    one position of its output; the shared cells are not a cycle
    """

    NESTED = """
(define-syntax twice
  (macro-rules []
    [(twice a)
     (let [[sub `(+ ,a 1)]]
       `(+ ,sub ,sub))]))

(var answer (twice 2))
"""

    SIBLINGS = """
(define-syntax pair-up
  (macro-rules []
    [(pair-up a)
     (let [[sub `(* ,a 2)]]
       `(#list ,sub ,sub))]))

(var answer (pair-up 3))
"""

    async def test_shared_operand(self):
        ns = await load("mh_shared_nested", self.NESTED)
        self.assertEqual(ns["answer"], 6)


    async def test_shared_siblings(self):
        ns = await load("mh_shared_siblings", self.SIBLINGS)
        self.assertEqual(ns["answer"], [6, 6])


class TestSetqFreeName(unittest.IsolatedAsyncioTestCase):

    SRC = """
(define-syntax bump
  (syntax-rules []
    [(bump) (setq counter (+ counter 1))]))

(var counter 0)
(bump)
(bump)
"""

    async def test_template_write_reaches_use_site_global(self):
        ns = await load("mh_setq", self.SRC)
        self.assertEqual(ns["counter"], 2)


class TestSetqInInlineScope(unittest.IsolatedAsyncioTestCase):
    """
    A template write of a name the template writes raw, expanded
    inside a let or class body in a function, reaches the function's
    own binding, as the same write outside the inline scope does
    """

    SRC = """
(define-syntax inc-i
  (syntax-rules []
    [(inc-i) (setq -'i (+ -'i 1))]))

(define [in-let]
  (var i 10)
  (let [[j 1]] (inc-i))
  i)

(define [in-nested-let]
  (var i 10)
  (let [[j 1]] (let [[k 2]] (inc-i)))
  i)

(define [in-class]
  (var i 10)
  (class C [] (inc-i))
  i)

(var from-let (in-let))
(var from-nested-let (in-nested-let))
(var from-class (in-class))
"""

    async def test_write_in_let(self):
        ns = await load("mh_setq_let", self.SRC)
        self.assertEqual(ns["from-let"], 11)


    async def test_write_in_nested_let(self):
        ns = await load("mh_setq_nested_let", self.SRC)
        self.assertEqual(ns["from-nested-let"], 11)


    async def test_write_in_class_body(self):
        ns = await load("mh_setq_class", self.SRC)
        self.assertEqual(ns["from-class"], 11)


class TestTemplateLambdaInInlineScope(unittest.IsolatedAsyncioTestCase):
    """
    A lambda a template writes, expanded inside an inline scope in a
    function, closes over the function's variables as the same lambda
    written by hand does: the scope captures what the lambda needs
    though the lambda completes after the scope has closed
    """

    SRC = """
(def show [v] v)

(define-syntax thunk
  (syntax-rules []
    [(thunk e) (lambda [] (show e))]))

(define-syntax bump
  (syntax-rules []
    [(bump v) (lambda [] (setq v (show (+ v 1))))]))

(var y "module y")
(var n 100)

(def let-hand [y] (let [[z 1]] ((lambda [] (show y)))))
(def let-macro [y] (let [[z 1]] ((thunk y))))

(def letrec-hand [y] (letrec [[f (lambda [] (show y))]] (f)))
(def letrec-macro [y] (letrec [[f (thunk y)]] (f)))

(def let-cc-hand [y] (let/cc k ((lambda [] (show y)))))
(def let-cc-macro [y] (let/cc k ((thunk y))))

(def class-hand [y] (class K [] (var m (lambda [] (show y)))) (K.m))
(def class-macro [y] (class K [] (var m (thunk y))) (K.m))

(def aside-hand [y] ((reset (shift k (lambda [] (show y))))))
(def aside-macro [y] ((reset (shift k (thunk y)))))

(def nested-hand [y]
  (let [[z 1]] (let [[w 2]] ((lambda [] (show y))))))
(def nested-macro [y]
  (let [[z 1]] (let [[w 2]] ((thunk y)))))

(def twice-hand [y]
  (let [[z 1]] (((lambda [] (show (lambda [] (show y))))))))
(def twice-macro [y]
  (let [[z 1]] (((thunk (thunk y))))))

(def write-hand [n]
  (let [[z 1]] ((lambda [] (setq n (show (+ n 1))))))
  n)
(def write-macro [n]
  (let [[z 1]] ((bump n)))
  n)

(var from-let #((let-hand "argument y") (let-macro "argument y")))
(var from-letrec
  #((letrec-hand "argument y") (letrec-macro "argument y")))
(var from-let-cc
  #((let-cc-hand "argument y") (let-cc-macro "argument y")))
(var from-class #((class-hand "argument y") (class-macro "argument y")))
(var from-aside #((aside-hand "argument y") (aside-macro "argument y")))
(var from-nested
  #((nested-hand "argument y") (nested-macro "argument y")))
(var from-twice #((twice-hand "argument y") (twice-macro "argument y")))
(var from-write #((write-hand 1) (write-macro 1)))
"""

    COFFEE = """
(pragma [compiler/resolution 'coffee])

(def show [v] v)

(define-syntax thunk
  (syntax-rules []
    [(thunk e) (lambda [] (show e))]))

(var y "module y")

(def let-hand [y] (let [[z 1]] ((lambda [] (show y)))))
(def let-macro [y] (let [[z 1]] ((thunk y))))

(var from-let #((let-hand "argument y") (let-macro "argument y")))
"""

    BOTH = ("argument y", "argument y")


    async def test_let(self):
        ns = await load("mh_scope_let", self.SRC)
        self.assertEqual(tuple(ns["from-let"]), self.BOTH)


    async def test_letrec(self):
        ns = await load("mh_scope_letrec", self.SRC)
        self.assertEqual(tuple(ns["from-letrec"]), self.BOTH)


    async def test_let_cc(self):
        ns = await load("mh_scope_let_cc", self.SRC)
        self.assertEqual(tuple(ns["from-let-cc"]), self.BOTH)


    async def test_class_body(self):
        ns = await load("mh_scope_class", self.SRC)
        self.assertEqual(tuple(ns["from-class"]), self.BOTH)


    async def test_shift_handler(self):
        ns = await load("mh_scope_aside", self.SRC)
        self.assertEqual(tuple(ns["from-aside"]), self.BOTH)


    async def test_nested_let(self):
        ns = await load("mh_scope_nested", self.SRC)
        self.assertEqual(tuple(ns["from-nested"]), self.BOTH)


    async def test_lambda_in_lambda(self):
        ns = await load("mh_scope_twice", self.SRC)
        self.assertEqual(tuple(ns["from-twice"]), self.BOTH)


    async def test_write(self):
        ns = await load("mh_scope_write", self.SRC)
        self.assertEqual(tuple(ns["from-write"]), (2, 2))
        self.assertEqual(ns["n"], 100)


    async def test_coffee_resolution(self):
        ns = await load("mh_scope_coffee", self.COFFEE)
        self.assertEqual(tuple(ns["from-let"]), self.BOTH)


class TestSuperInFunctionLocalClass(unittest.IsolatedAsyncioTestCase):
    """
    A method that calls super, in a class defined inside a function,
    closes over the function's variables: super is a macro, so the
    method is a function a template wrote into the class body
    """

    SRC = """
(class Base []
  (def tag [self] "base"))

(def make [label]
  (class Made [Base]
    (def tag [self] (+ label ">" (call-attr (super) tag))))
  Made)

(var tagged (call-attr ((make "made")) tag))
"""

    async def test_method_reads_function_variable(self):
        ns = await load("mh_super_local_class", self.SRC)
        self.assertEqual(ns["tagged"], "made>base")


class TestResolvedRequestMatchesHandWritten(unittest.IsolatedAsyncioTestCase):
    """
    A template reference written raw, to a name the function declares,
    is a local like the hand-written reference, not a closure need too
    """

    SRC = """
(define-syntax inc-i
  (syntax-rules []
    [(inc-i) (setq -'i (+ -'i 1))]))

(define [f] (var i 10) (inc-i) i)
(define [g] (var i 10) (setq i (+ i 1)) i)
"""

    async def test_namespace_spec_matches(self):
        ns = await load("mh_resolved_request", self.SRC)
        f_spec = ns["f"].code.namespace_spec
        g_spec = ns["g"].code.namespace_spec
        self.assertEqual(
            (f_spec.local_syms, f_spec.closure_syms, f_spec.global_syms),
            (g_spec.local_syms, g_spec.closure_syms, g_spec.global_syms))
        self.assertEqual((await ns["f"](), await ns["g"]()), (11, 11))


class TestTemplateParameterLabels(unittest.IsolatedAsyncioTestCase):
    """
    A parameter a template introduces binds apart from the caller's
    names; one the template writes raw is the caller's label, a
    keyword call reaches it, and the template reads it raw as well
    """

    SRC = """
(define-syntax wrap
  (syntax-rules []
    [(wrap body) (lambda [x] body)]))

(define-syntax make-pair-fn
  (syntax-rules []
    [(make-pair-fn name) (define [name -'x -'y] #(-'x -'y))]))

(var x "outer")
(var wrapped ((wrap x) "param"))

(make-pair-fn pair-of)
(var by-keyword (pair-of y: 2 x: 1))
"""

    async def test_template_parameter_does_not_capture(self):
        ns = await load("mh_param_private", self.SRC)
        self.assertEqual(ns["wrapped"], "outer")


    async def test_raw_parameter_takes_keyword(self):
        ns = await load("mh_param_label", self.SRC)
        self.assertEqual(ns["by-keyword"], (1, 2))


class TestDynWindThunksInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    The before, body, and after thunks of a dyn-wind a template writes
    reach the template's own helper, defined after the function that
    uses it, as the body of a lambda would
    """

    SRC = """
(var out #[])
(define [hlp x] (out.append (* 100 x)))

(define-syntax make-go
  (syntax-rules []
    [(make-go go)
     (begin
       (define [go] (dyn-wind (hlp 1) (hlp 2) (hlp 3)))
       (define [hlp x] (out.append x)))]))

(make-go go)
(go)
"""

    async def test_thunks_reach_template_helper(self):
        ns = await load("mh_dyn_wind", self.SRC)
        self.assertEqual(list(ns["out"]), [1, 2, 3])


class TestDottedTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A dotted template expands to a dotted form, its tail quoted as the
    plain symbol the template wrote
    """

    SRC = """
(define-syntax d
  (syntax-rules []
    [(d a) (quote (a . tail))]))

(define-syntax e
  (syntax-rules []
    [(e a b) (quote (a . b))]))

(var dotted (d 1))
(var spliced (e 1 (2 3)))
(var bound-tail (e 1 z))
"""

    async def test_dotted_tail_survives(self):
        ns = await load("mh_dotted", self.SRC)
        self.assertEqual(ns["dotted"].car, 1)
        self.assertIs(ns["dotted"].cdr, symbol("tail"))


    async def test_pattern_variable_tail(self):
        ns = await load("mh_dotted_var", self.SRC)
        self.assertEqual(list(unpack(ns["spliced"])), [1, 2, 3])
        self.assertEqual(ns["bound-tail"].car, 1)
        self.assertIs(ns["bound-tail"].cdr, symbol("z"))


class TestRecursiveMacro(unittest.IsolatedAsyncioTestCase):
    """
    A recursive template passes a use-site identifier into itself under
    its own binder of the same name
    """

    SRC = """
(define-syntax my-or
  (syntax-rules []
    [(my-or) False]
    [(my-or e) e]
    [(my-or e rest ...) (let [[t e]] (if t t (my-or rest ...)))]))

(var t 5)
(var picked (my-or False t))
(var first-wins (my-or 3 t))
"""

    async def test_use_site_name_survives_recursion(self):
        ns = await load("mh_recursive", self.SRC)
        self.assertEqual(ns["picked"], 5)
        self.assertEqual(ns["first-wins"], 3)


class TestNamedLambdaInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A named lambda or named let a template writes binds itself under
    the template's own name: its self-calls recurse, and the use site's
    binding of the same spelling is not captured
    """

    SRC = """
(define-syntax retrying-lambda
  (syntax-rules []
    [(retrying-lambda expr)
     (lambda attempt [n] (if (< n 3) (attempt (+ n 1)) #(n expr)))]))

(define-syntax retrying-let
  (syntax-rules []
    [(retrying-let expr)
     (let attempt [[n 0]] (if (< n 3) (attempt (+ n 1)) #(n expr)))]))

(define-syntax retrying-inner
  (syntax-rules []
    [(retrying-inner expr)
     (lambda attempt [n]
       ((lambda [] (if (< n 3) (attempt (+ n 1)) #(n expr)))))]))

(var attempt (lambda [n] "caller"))
(var by-lambda ((retrying-lambda "done") 0))
(var by-let (retrying-let "done"))
(var by-inner ((retrying-inner "done") 0))
(var use-site ((retrying-lambda (attempt 9)) 0))
"""

    async def test_named_lambda_recurses(self):
        ns = await load("mh_named_lambda", self.SRC)
        self.assertEqual(ns["by-lambda"], (3, "done"))


    async def test_named_let_recurses(self):
        ns = await load("mh_named_let", self.SRC)
        self.assertEqual(ns["by-let"], (3, "done"))


    async def test_inner_lambda_self_call_recurses(self):
        ns = await load("mh_named_inner", self.SRC)
        self.assertEqual(ns["by-inner"], (3, "done"))


    async def test_use_site_binding_is_not_captured(self):
        ns = await load("mh_named_use_site", self.SRC)
        self.assertEqual(ns["use-site"], (3, "caller"))


class TestParameterNameInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A parameter name is a label addressed by its spelling: a template
    reads and binds the parameter a caller or a module names, and the
    parameter a template declares is the one it parameterizes
    """

    READS_MODULE_PARAMETER = """
(define-parameter depth 0)

(define-syntax rd
  (syntax-rules []
    [(rd) (parameterq depth 9)]))

(var outer (rd))
(var inner (parameterize [[depth 4]] (rd)))
"""

    OWNS_PARAMETER = """
(define-syntax scoped
  (syntax-rules []
    [(scoped body)
     (begin
       (define-parameter p 1)
       (parameterize [[p 5]] body))]))

(var answer (scoped (parameterq p)))
"""

    async def test_template_reads_module_parameter(self):
        ns = await load("mh_param_read", self.READS_MODULE_PARAMETER)
        self.assertEqual(ns["outer"], 9)
        self.assertEqual(ns["inner"], 4)


    async def test_template_owns_parameter(self):
        ns = await load("mh_param_own", self.OWNS_PARAMETER)
        self.assertEqual(ns["answer"], 5)


class TestTryInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A try form a template writes carries a scoped exception type; the
    try special rebuilds its clauses with pycons, which must accept a
    gensym as a leaf
    """

    SRC = """
(define-syntax guarded
  (syntax-rules []
    [(guarded body) (try body (except: ZeroDivisionError "caught"))]))

(var outcome (guarded (/ 1 0)))
(var passthru (guarded 7))
"""

    async def test_marked_exception_type_compiles(self):
        ns = await load("mh_try", self.SRC)
        self.assertEqual(ns["outcome"], "caught")
        self.assertEqual(ns["passthru"], 7)


class TestDefineGlobalInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A global a template defines is bound under its marked spelling, and
    the template's own references reach it from the same scope, from a
    closure, and from an inline scope
    """

    SRC = """
(define-syntax top
  (syntax-rules []
    [(top) (begin (global var ga 5) ga)]))

(define-syntax scoped
  (syntax-rules []
    [(scoped) (let [] (global var gb 6) gb)]))

(define-syntax closed
  (syntax-rules []
    [(closed) (begin (global var gc 7) ((lambda [] gc)))]))

(define-syntax scoped-closed
  (syntax-rules []
    [(scoped-closed) (let [] (global var gd 8) ((lambda [] gd)))]))

(var a (top))
(var b (scoped))
(var c (closed))
(var d (scoped-closed))
"""

    async def test_global_visible_to_template_references(self):
        ns = await load("mh_define_global", self.SRC)
        self.assertEqual((ns["a"], ns["b"], ns["c"], ns["d"]), (5, 6, 7, 8))
        for bare in ("ga", "gb", "gc", "gd"):
            self.assertNotIn(bare, ns)


class TestGeneratedMatchPatterns(unittest.IsolatedAsyncioTestCase):
    """
    A syntax-match or macro-match transformer a template defines
    carries marked pattern atoms; the registry head and slot must still
    lower, and the slot must keep the mark the template references
    """

    SRC = """
(define-syntax mk-double
  (syntax-rules []
    [(mk-double name)
     (define-syntax name (syntax-match [(name (VALUE x)) (+ x x)]))]))

(define-syntax mk-triple
  (syntax-rules []
    [(mk-triple name)
     (define-syntax name (macro-match [(name (VALUE x)) `(* 3 ,x)]))]))

(mk-double twice)
(mk-triple thrice)
(var doubled (twice 21))
(var tripled (thrice 5))
"""

    async def test_generated_syntax_match(self):
        ns = await load("mh_gen_syntax_match", self.SRC)
        self.assertEqual(ns["doubled"], 42)


    async def test_generated_macro_match(self):
        ns = await load("mh_gen_macro_match", self.SRC)
        self.assertEqual(ns["tripled"], 15)


class TestPatternTagsInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    The keyword tags and payloads of a pattern a template writes are
    marked; a :: annotation, a quoted symbol, and a min: option are read
    by their bare spelling
    """

    SRC = """
(define-syntax classify
  (syntax-rules []
    [(classify v)
     (match v
       [[x :: int] when: (> x 10) "big"]
       [[x :: int] "small"]
       [['go] "go"]
       [else: "other"])]))

(define-syntax at-least-one
  (syntax-rules []
    [(at-least-one name)
     (define-syntax name (syntax-match [(name (REST r min: 1)) (quote r)]))]))

(at-least-one some)
(var big (classify 42))
(var small (classify 3))
(var go (classify 'go))
(var other (classify "x"))
(var gathered (some 1 2))
"""

    async def test_annotated_case_pattern(self):
        ns = await load("mh_pattern_tags", self.SRC)
        self.assertEqual(
            (ns["big"], ns["small"], ns["go"], ns["other"]),
            ("big", "small", "go", "other"))


    async def test_generated_min_option(self):
        ns = await load("mh_pattern_min", self.SRC)
        self.assertEqual(list(unpack(ns["gathered"])), [1, 2])


class TestClassPatternInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A class pattern a template writes names the class and its keyword
    fields by their bare spelling, and binds its captures under the
    marked one
    """

    SRC = """
(class Point []
  (var __match_args__ #("x" "y"))
  (define [__init__ self x y]
    (set-attr self x x)
    (set-attr self y y)))

(define-syntax sum-point
  (syntax-rules []
    [(sum-point v)
     (match v
       [[Point[x y]] (+ x y)]
       [else: "no"])]))

(define-syntax y-of
  (syntax-rules []
    [(y-of v)
     (match v
       [[Point[y: y]] y]
       [else: "no"])]))

(define-syntax self-y
  (syntax-rules []
    [(self-y v)
     (match v
       [[Point[x: 1 y]] y]
       [else: "no"])]))

(var summed (sum-point (Point 1 2)))
(var missed (sum-point 3))
(var keyed (y-of (Point 1 2)))
(var selfed (self-y (Point 1 5)))
"""

    async def test_positional_fields(self):
        ns = await load("mh_class_pattern", self.SRC)
        self.assertEqual(ns["summed"], 3)
        self.assertEqual(ns["missed"], "no")


    async def test_keyword_and_self_binding_fields(self):
        ns = await load("mh_class_pattern_kw", self.SRC)
        self.assertEqual(ns["keyed"], 2)
        self.assertEqual(ns["selfed"], 5)


class TestTemplateBoundPatternType(unittest.IsolatedAsyncioTestCase):
    """
    A type name in a match pattern a template writes reaches the
    template's own binding of that name, over the use site's
    """

    SRC = """
(class A []
  (var __match_args__ #("x"))
  (define [__init__ self x] (set-attr self x x)))

(class B []
  (var __match_args__ #("x"))
  (define [__init__ self x] (set-attr self x x)))

(var Kind str)
(var Shape A)

(define-syntax typed
  (syntax-rules []
    [(typed v)
     (let [[Kind int]]
       (match v
         [[(x :: Kind)] "int"]
         [else: "other"]))]))

(define-syntax shaped
  (syntax-rules []
    [(shaped v)
     (let [[Shape B]]
       (match v
         [[Shape[x]] x]
         [else: "other"]))]))

(var typed-int (typed 3))
(var typed-str (typed "s"))
(var shaped-b (shaped (B 7)))
(var shaped-a (shaped (A 8)))
"""

    async def test_typed_capture(self):
        ns = await load("mh_pattern_type", self.SRC)
        self.assertEqual(ns["typed-int"], "int")
        self.assertEqual(ns["typed-str"], "other")


    async def test_class_sugar(self):
        ns = await load("mh_pattern_class", self.SRC)
        self.assertEqual(ns["shaped-b"], 7)
        self.assertEqual(ns["shaped-a"], "other")


class TestGeneratedKeywordLiteral(unittest.IsolatedAsyncioTestCase):
    """
    A keyword literal in a rule pattern a template writes matches a
    use-site keyword by its bare spelling
    """

    SRC = """
(define-syntax mk-pick
  (syntax-rules []
    [(mk-pick name)
     (define-syntax name (syntax-rules [] [(name a then: b) b]))]))

(mk-pick pick)
(var picked (pick 1 then: 2))
"""

    async def test_keyword_literal_matches(self):
        ns = await load("mh_keyword_literal", self.SRC)
        self.assertEqual(ns["picked"], 2)


class TestQuasiquotedBlockPeers(unittest.IsolatedAsyncioTestCase):
    """
    A block quasiquote in a template is lowered by the layout handlers
    after transcription marked its heads; a peer block such as else
    must still be gathered under its bare head
    """

    SRC = """
define-syntax guard-form:
  syntax-rules []:
    guard-form test a b:
      `begin:
        if test:
          a
        else:
          b

var form (guard-form True 1 2)
"""

    async def test_else_peer_is_gathered(self):
        ns = await load("mh_block_peers", self.SRC)
        outer = list(unpack(ns["form"]))
        self.assertEqual(len(outer), 2)
        cond = list(unpack(outer[1]))
        self.assertEqual(len(cond), 3)
        last = list(unpack(cond[2]))
        self.assertIs(strip_mark(last[0]), keyword("else"))
        self.assertEqual(last[1], 2)


class TestImportInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    An import a template writes binds under the template's marked
    spelling: the template's own references reach it and a use-site
    binding of the same name is untouched
    """

    SRC = """
(var environ "mine")
(var os "mine too")
(var p "and me")

(define-syntax os-environ
  (syntax-rules []
    [(os-environ) (begin (import-from os environ) environ)]))

(define-syntax os-sep
  (syntax-rules []
    [(os-sep) (begin (import os) os.sep)]))

(define-syntax path-sep
  (syntax-rules []
    [(path-sep) (begin (import [os.path as: p]) p.sep)]))

(var imported-environ (os-environ))
(var imported-sep (os-sep))
(var renamed-sep (path-sep))
"""

    async def test_import_from_member(self):
        ns = await load("mh_import_from", self.SRC)
        self.assertNotEqual(ns["imported-environ"], "mine")
        self.assertEqual(ns["environ"], "mine")


    async def test_import_module_and_renamed_member(self):
        ns = await load("mh_import", self.SRC)
        self.assertIsInstance(ns["imported-sep"], str)
        self.assertEqual(ns["imported-sep"], ns["renamed-sep"])
        self.assertEqual(ns["os"], "mine too")
        self.assertEqual(ns["p"], "and me")


class TestTemplateKeywordFormals(unittest.IsolatedAsyncioTestCase):
    """
    A formal a template writes with a keyword is the template's own:
    callers pass it by its plain name, and a caller's name does not
    reach it
    """

    SRC = """
(define-syntax mk-order
  (syntax-rules []
    [(mk-order) (lambda [slices: 7] slices)]))

(define-syntax mk-extra
  (syntax-rules []
    [(mk-extra) (lambda [*: rest toppings: 3] toppings)]))

(define-syntax with-count
  (syntax-rules []
    [(with-count body) ((lambda [count: 1] body))]))

(var order (mk-order))
(var defaulted (order))
(var given (order slices: 2))

(var extra (mk-extra))
(var extra-default (extra))
(var extra-given (extra toppings: 5))

(var count 10)
(var spliced (with-count count))
"""

    async def test_keyword_formal(self):
        ns = await load("mh_kw_formal", self.SRC)
        self.assertEqual((ns["defaulted"], ns["given"]), (7, 2))
        self.assertEqual(ns["order"].formals.kwd, ("slices",))


    async def test_keyword_only_formal(self):
        ns = await load("mh_kw_only_formal", self.SRC)
        self.assertEqual((ns["extra-default"], ns["extra-given"]), (3, 5))
        self.assertEqual(ns["extra"].formals.kwd_only, ("toppings",))


    async def test_callers_name_does_not_reach_it(self):
        ns = await load("mh_kw_formal_splice", self.SRC)
        self.assertEqual(ns["spliced"], 10)


class TestTemplateKeywordData(unittest.IsolatedAsyncioTestCase):
    """
    A keyword a template writes is the plain keyword wherever it
    becomes a value or names an argument
    """

    SRC = """
(define-syntax quoted
  (syntax-rules [] [(quoted) (quote tacos:)]))

(define-syntax quoted-list
  (syntax-rules [] [(quoted-list) (quote (beer: 1))]))

(define-syntax call-with
  (syntax-rules [] [(call-with f) (f slices: 2)]))

(define-syntax pick
  (syntax-rules [] [(pick a then: b) b]))

(define-syntax pick-second
  (syntax-rules [] [(pick-second) (pick 1 then: 2)]))

(def order [slices: 6] slices)

(var one (quoted))
(var several (quoted-list))
(var called (call-with order))
(var picked (pick-second))
"""

    async def test_quoted_keyword(self):
        ns = await load("mh_kw_quoted", self.SRC)
        self.assertIs(ns["one"], keyword("tacos"))
        self.assertIs(ns["several"].car, keyword("beer"))


    async def test_keyword_argument(self):
        ns = await load("mh_kw_argument", self.SRC)
        self.assertEqual(ns["called"], 2)


    async def test_keyword_literal_of_another_macro(self):
        ns = await load("mh_kw_literal_use", self.SRC)
        self.assertEqual(ns["picked"], 2)


class TestClassMembersInTemplate(unittest.IsolatedAsyncioTestCase):
    """
    A name a template binds in a class body is the template's own, as
    in any scope. A member meant as an attribute of the class is
    written raw
    """

    SRC = """
(define-syntax mk-greeter
  (syntax-rules []
    [(mk-greeter name)
     (class name []
       (var -'greeting "hi")
       (define [-'greet self] (#str self.greeting " there")))]))

(mk-greeter Greeter)
(var greeter (Greeter))
(var said (greeter.greet))
"""

    async def test_raw_members_are_attributes(self):
        ns = await load("mh_class_members", self.SRC)
        self.assertEqual(ns["said"], "hi there")
        names = [n for n in dir(ns["Greeter"]) if not n.startswith("_")]
        self.assertEqual(sorted(names), ["greet", "greeting"])


    BINDERS_SRC = """
(import-from contextlib nullcontext)

(define-syntax mk-binders
  (syntax-rules []
    [(mk-binders name)
     (class name []
       (import-from math -'pi)
       (import -'math)
       (with [-'cm (nullcontext 5)] None)
       (define [-'get-pi self] self.pi))]))

(mk-binders Binders)
(var got-pi ((Binders).get-pi))
"""

    async def test_other_raw_binders_are_attributes(self):
        import math
        ns = await load("mh_class_binders", self.BINDERS_SRC)
        cls = ns["Binders"]
        self.assertEqual([n for n in vars(cls) if "#" in n], [])
        names = [n for n in vars(cls) if not n.startswith("_")]
        self.assertEqual(sorted(names), ["cm", "get-pi", "math", "pi"])
        self.assertEqual(ns["got-pi"], math.pi)
        self.assertEqual((cls.cm, cls.math), (5, math))


    READ_SRC = """
(define-syntax mk-shouter
  (syntax-rules []
    [(mk-shouter name)
     (class name []
       (var -'greeting "hi")
       (var -'shout (#str -'greeting "!")))]))

(mk-shouter Shouter)
"""

    async def test_member_read_in_the_class_body(self):
        """
        A template reads a raw member it defined earlier in the same
        class body
        """

        ns = await load("mh_class_member_read", self.READ_SRC)
        self.assertEqual(ns["Shouter"].shout, "hi!")


    PRIVATE_SRC = """
(define-syntax mk-box
  (syntax-rules []
    [(mk-box name)
     (class name []
       (var slices 8)
       (var -'counted (+ slices 1)))]))

(mk-box Box)
"""

    async def test_unescaped_member_is_the_templates_own(self):
        ns = await load("mh_class_member_private", self.PRIVATE_SRC)
        self.assertEqual(ns["Box"].counted, 9)
        self.assertFalse(hasattr(ns["Box"], "slices"))


    FREE_SRC = """
(var slices 8)

(define-syntax count-slices
  (syntax-rules []
    [(count-slices) slices]))

(class Box []
  (var slices 2)
  (var counted (count-slices)))
"""

    async def test_callers_member_does_not_capture_a_free_name(self):
        """
        A template's free name is its module's, inside a class body
        whose own member has the same name
        """

        ns = await load("mh_class_member_free", self.FREE_SRC)
        self.assertEqual(ns["Box"].counted, 8)
        self.assertEqual(ns["Box"].slices, 2)


class TestFunctionBodyDeferral(unittest.IsolatedAsyncioTestCase):
    """
    A function body referencing no marked name completes when its lambda
    closes; one referencing a template binder completes with its
    enclosing fragment, which is marked in turn
    """

    SRC = """
(def plain [n] (lambda [] n))

(define-syntax make-counter
  (syntax-rules []
    [(make-counter) (let [[count 0]] (lambda [] count))]))

(var counter (make-counter))
(var from-plain ((plain 3)))
(var from-counter (counter))
"""

    async def test_only_marked_bodies_defer(self):
        seen = []
        real = lambda_.function_constant

        def record(compiler, parent, body, name, formals_spec):
            const = real(compiler, parent, body, name, formals_spec)
            # bootstrap modules compiled lazily on first use are not
            # this source's functions
            if compiler.module.__name__ == "mh_deferral":
                seen.append((type(const), parent.marked))
            return const

        with mock.patch.object(lambda_, "function_constant", record):
            ns = await load("mh_deferral", self.SRC)

        self.assertEqual(seen, [
            (FunctionSpec, False),
            (FunctionSpec, False),
            (HygieneFunctionSpec, True),
        ])
        self.assertEqual(ns["from-plain"], 3)
        self.assertEqual(ns["from-counter"], 0)


    SELF_BOUND_SRC = """
(define [f] (var g (gensym-thunk (+ %1 1))) (g 2))
(var result (f))
"""

    async def test_self_bound_marks_complete_now(self):
        seen = []
        real = lambda_.function_constant

        def record(compiler, parent, body, name, formals_spec):
            const = real(compiler, parent, body, name, formals_spec)
            # bootstrap modules compiled lazily on first use are not
            # this source's functions
            if compiler.module.__name__ == "mh_self_bound":
                seen.append(type(const))
            return const

        with mock.patch.object(lambda_, "function_constant", record):
            ns = await load("mh_self_bound", self.SELF_BOUND_SRC)

        self.assertTrue(seen)
        self.assertEqual(set(seen), {FunctionSpec})
        self.assertEqual(ns["result"], 3)


    OWN_GLOBAL_SRC = """
(define-syntax top
  (syntax-rules []
    [(top) (begin (global var ga 5) ga)]))

(define [f] (top))
(var result (f))
"""

    async def test_own_global_completes_now(self):
        seen = []
        real = lambda_.function_constant

        def record(compiler, parent, body, name, formals_spec):
            const = real(compiler, parent, body, name, formals_spec)
            if compiler.module.__name__ == "mh_own_global":
                seen.append(type(const))
            return const

        with mock.patch.object(lambda_, "function_constant", record):
            ns = await load("mh_own_global", self.OWN_GLOBAL_SRC)

        self.assertEqual(seen, [FunctionSpec])
        self.assertEqual(ns["result"], 5)


# The end.
