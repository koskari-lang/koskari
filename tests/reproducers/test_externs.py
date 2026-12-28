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
tests.reproducers.test_externs

A free name a macro template writes is the binding of that name in the
module the macro was defined in, whatever the use site binds

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import subprocess
import sys

import pytest

from textwrap import dedent

from koskari.bootstrap import builtins_namespace
from koskari.exceptions import CompilerError
from koskari.hygiene import finalize_expansion
from koskari.lib import Code, FunctionSpec, demand_call, gensym
from koskari.serialize import compile_ki_file_to_kio

from .externs_fixture import ModulesCase


pytestmark = pytest.mark.phase_reproducers


PROVIDER = """
(var value "provider")

(define-syntax get-value
  (syntax-rules [] [(get-value) value]))

(define-syntax put-value
  (syntax-rules [] [(put-value x) (set! value x)]))

(define-syntax get-twice
  (syntax-rules [] [(get-twice) #(value (get-value))]))

(define-syntax size-of
  (syntax-rules [] [(size-of x) (sorted x)]))

(define-syntax put-abs
  (syntax-rules [] [(put-abs x) (set! abs x)]))

(define-syntax get-absent
  (syntax-rules [] [(get-absent) absent]))

(define-syntax raw-value
  (syntax-rules [] [(raw-value) -'value]))

(def rebind [x] (global var value) (set! value x))
"""


IMPORTS = """
(import-from ext_provider
  compile/get-value compile/put-value compile/get-twice compile/size-of
  compile/put-abs compile/get-absent compile/raw-value)
"""


def function_specs(fn):
    """
    The NamespaceSpecs of a function and of the functions in its pool
    """

    todo = [fn.code]
    out = []
    while todo:
        code = todo.pop()
        out.append(code.namespace_spec)
        for const in code.constants_pool:
            if isinstance(const, FunctionSpec):
                todo.append(const.code)
            elif isinstance(const, Code):
                todo.append(const)
    return out


class ExternsCase(ModulesCase):
    """
    The provider module, and a way to load a module using its macros
    """

    provider_source = PROVIDER


    def setUp(self):
        super().setUp()
        self.provider = self.module("ext_provider", self.provider_source)


    def user(self, src, name="ext_user"):
        return self.module(name, IMPORTS + dedent(src))


class TestOtherModule(ExternsCase):


    def test_module_level(self):
        """
        Root code carries its externs
        """

        mod = self.user("""
        (var got (get-value))
        (put-value "written")
        (var after (get-value))
        """)
        self.assertEqual(mod.got, "provider")
        self.assertEqual(mod.after, "written")
        self.assertEqual(self.provider.value, "written")
        self.assertFalse(hasattr(mod, "value"))


    def test_module_level_beside_a_binding(self):
        mod = self.user("""
        (var value "user")
        (var got (get-value))
        (put-value "written")
        """)
        self.assertEqual(mod.got, "provider")
        self.assertEqual(mod.value, "user")
        self.assertEqual(self.provider.value, "written")


    def test_formal(self):
        mod = self.user("""
        (def read [value] #((get-value) value))
        (def write [value] (put-value "written") value)
        """)
        self.assertEqual(
            demand_call(mod.read, "arg"), ("provider", "arg"))
        self.assertEqual(demand_call(mod.write, "arg"), "arg")
        self.assertEqual(self.provider.value, "written")


    def test_body_var(self):
        mod = self.user("""
        (def read []
          (var value "local")
          #((get-value) value))
        (def write []
          (var value "local")
          (put-value "written")
          value)
        """)
        self.assertEqual(demand_call(mod.read), ("provider", "local"))
        self.assertEqual(demand_call(mod.write), "local")
        self.assertEqual(self.provider.value, "written")


    def test_enclosing_function(self):
        mod = self.user("""
        (def read [value] (lambda [] #((get-value) value)))
        (def write [value] (lambda [] (put-value "written") value))
        """)
        self.assertEqual(
            demand_call(demand_call(mod.read, "arg")), ("provider", "arg"))
        self.assertEqual(demand_call(demand_call(mod.write, "arg")), "arg")
        self.assertEqual(self.provider.value, "written")


    def test_let_in_a_function(self):
        mod = self.user("""
        (def read []
          (let [[value "local"]]
            (let [[z 1]] #((get-value) value))))
        (def write []
          (let [[value "local"]]
            (let [[z 1]] (put-value "written") value)))
        """)
        self.assertEqual(demand_call(mod.read), ("provider", "local"))
        self.assertEqual(demand_call(mod.write), "local")
        self.assertEqual(self.provider.value, "written")


    def test_let_at_module_level(self):
        mod = self.user("""
        (var got
          (let [[value "local"]] #((get-value) value)))
        (var after
          (let [[value "local"]] (put-value "written") value))
        """)
        self.assertEqual(mod.got, ("provider", "local"))
        self.assertEqual(mod.after, "local")
        self.assertEqual(self.provider.value, "written")


    def test_class_body(self):
        mod = self.user("""
        (class C []
          (var value "attr")
          (var got (get-value))
          (put-value "written")
          (def method [self] (get-value)))
        """)
        self.assertEqual(mod.C.value, "attr")
        self.assertEqual(mod.C.got, "provider")
        self.assertEqual(demand_call(mod.C().method), "written")
        self.assertEqual(self.provider.value, "written")
        self.assertNotIn("extern value@ext_provider", vars(mod.C))


    def test_rebind_in_the_origin_is_seen(self):
        mod = self.user("(def read [] (get-value))")
        self.assertEqual(demand_call(mod.read), "provider")
        demand_call(self.provider.rebind, "again")
        self.assertEqual(demand_call(mod.read), "again")
        self.provider.value = "outside"
        self.assertEqual(demand_call(mod.read), "outside")


    def test_one_slot_per_name(self):
        mod = self.user("""
        (def read [] #((get-value) (get-value) (get-twice)))
        """)
        self.assertEqual(
            demand_call(mod.read),
            ("provider", "provider", ("provider", "provider")))
        spec = mod.read.code.namespace_spec
        self.assertEqual(
            spec.extern_syms,
            (("extern value@ext_provider", vars(self.provider), "value",
              False),))
        self.assertEqual(spec.closure_syms, ())


    def test_enclosing_function_closes_over_no_alias(self):
        mod = self.user("(def outer [] (lambda [] (get-value)))")
        outer, inner = function_specs(mod.outer)
        self.assertEqual(outer.extern_syms, ())
        self.assertEqual(outer.closure_syms, ())
        self.assertEqual(len(inner.extern_syms), 1)


    def test_builtin_read_binds_nothing(self):
        mod = self.user("""
        (def sorted [x] "user")
        (def read [x] #((size-of x) (sorted x)))
        """)
        self.assertEqual(demand_call(mod.read, [2, 1]), ([1, 2], "user"))
        self.assertFalse(vars(self.provider).bound("sorted"))
        self.assertFalse(vars(self.provider).bound("abs"))


    def test_builtin_written_becomes_the_origins(self):
        mod = self.user("""
        (put-abs "written")
        (def read [] abs)
        """)
        self.assertEqual(vars(self.provider)["abs"], "written")
        self.assertIs(demand_call(mod.read), abs)


    def test_written_from_a_let_at_module_level(self):
        """
        The write is the module body's alone; no function records it
        """

        self.user('(let [[z 1]] (put-abs "written"))')
        self.assertEqual(vars(self.provider)["abs"], "written")


    def test_raw_name_is_the_use_sites(self):
        mod = self.user("""
        (def read [value] (raw-value))
        """)
        self.assertEqual(demand_call(mod.read, "arg"), "arg")


    def test_one_name_from_two_modules(self):

        self.module("ext_other", PROVIDER.replace(
            '"provider"', '"other"').replace("get-value", "get-other"))
        mod = self.module("ext_both", """
        (import-from ext_provider compile/get-value)
        (import-from ext_other compile/get-other)
        (def read [value] #((get-value) (get-other) value))
        """)
        self.assertEqual(
            demand_call(mod.read, "arg"), ("provider", "other", "arg"))


    def test_name_written_by_an_overlay_is_the_use_sites(self):
        mod = self.user("""
        (def in_let [value]
          (let-syntax local-get
              (syntax-rules [] [(local-get) value])
            (local-get)))
        """)
        self.assertEqual(demand_call(mod.in_let, "arg"), "arg")


    def test_gensym_without_an_origin(self):
        from koskari.compile.compiler import Compiler
        from koskari.module import new_module

        mod = new_module("ext_gensym")
        mod.value = "module"
        hand = gensym("value")
        compiler = Compiler("ext_gensym", mod)
        self.assertIsNone(hand.origin)
        frag = compiler.full_compile(finalize_expansion(hand))
        expr = frag.as_expression(vars(mod))
        self.assertEqual(expr.code.namespace_spec.extern_syms, ())


    def test_macro_generating_macro(self):
        """
        The inner template was written by the provider's macro, so its
        free name is the provider's
        """

        self.module("ext_maker", """
        (var value "maker")
        (define-syntax make-getter
          (syntax-rules []
            [(make-getter name)
             (define-syntax name
               (syntax-rules [] [(name) value]))]))
        """)
        self.module("ext_middle", """
        (import-from ext_maker compile/make-getter)
        (var value "middle")
        (make-getter get-made)
        """)
        mod = self.module("ext_end", """
        (import-from ext_middle compile/get-made)
        (def read [value] #((get-made) value))
        """)
        self.assertEqual(demand_call(mod.read, "arg"), ("maker", "arg"))


class TestSameModule(ExternsCase):
    """
    The macro's module and the use site are one, and a local shadows
    the name
    """

    USES = """
    (def formal [value] #((get-value) value))
    (def body_var [] (var value "local") #((get-value) value))
    (def let_var []
      (let [[value "local"]]
        (let [[z 1]] #((get-value) value))))
    (def beside []
      #((get-value) (let [[value "local"]] (let [[z 1]] (get-value)))))
    (def enclosing [value] (lambda [] #((get-value) value)))
    (def write [value] (put-value "written") value)
    (def write_let []
      (let [[value "local"]] (let [[z 1]] (put-value "let") value)))
    (def plain [] (get-value))
    (var at_top (let [[value "local"]] #((get-value) value)))
    (class C []
      (var value "attr")
      (var got (get-value)))
    """

    provider_source = PROVIDER + dedent(USES)


    def test_shadowed(self):
        mod = self.provider
        self.assertEqual(demand_call(mod.formal, "arg"), ("provider", "arg"))
        self.assertEqual(demand_call(mod.body_var), ("provider", "local"))
        self.assertEqual(demand_call(mod.let_var), ("provider", "local"))
        self.assertEqual(demand_call(mod.beside), ("provider", "provider"))
        self.assertEqual(
            demand_call(demand_call(mod.enclosing, "arg")),
            ("provider", "arg"))
        self.assertEqual(mod.at_top, ("provider", "local"))
        self.assertEqual((mod.C.value, mod.C.got), ("attr", "provider"))


    def test_shadowed_write(self):
        mod = self.provider
        self.assertEqual(demand_call(mod.write, "arg"), "arg")
        self.assertEqual(mod.value, "written")
        self.assertEqual(demand_call(mod.write_let), "local")
        self.assertEqual(mod.value, "let")


    def test_unshadowed_name_is_an_ordinary_one(self):
        spec = self.provider.plain.code.namespace_spec
        self.assertEqual(spec.extern_syms, ())
        self.assertEqual(spec.closure_syms, ("value",))


class TestCoreMacros(ExternsCase):


    def test_builtin_is_not_captured(self):
        """
        A core macro reads the builtins it names, whatever the module
        using it binds under those names
        """

        mod = self.user("""
        (def read [repr len str list tuple next iter]
          (var out #[])
          (for-each [i #[1 2 3]]
            (when (> i 1) (out.append i)))
          (list-each [i out] (* i 2)))
        """)
        self.assertEqual(
            demand_call(mod.read, *([None] * 7)), [4, 6])


    def test_core_template_may_not_write_a_builtin(self):
        mark = 91
        form = self.core_write("len", mark)
        with self.assertRaises(CompilerError) as caught:
            self.compile_form(form)
        self.assertIn("'len'", str(caught.exception))


    def core_write(self, name, mark):
        from koskari.hygiene import mark_atom
        from koskari.lib import cons, nil, symbol

        atom = mark_atom(symbol(name), mark, builtins_namespace())
        return cons(symbol("setq"), atom, 1, nil)


    def compile_form(self, form):
        from koskari.compile.compiler import Compiler
        from koskari.module import new_module

        mod = new_module("ext_core")
        compiler = Compiler("ext_core", mod)
        return compiler.full_compile(form).as_expression(vars(mod))


class TestUnboundAndLate(ExternsCase):


    provider_source = PROVIDER + """
(define-syntax get-late
  (syntax-rules [] [(get-late) (late)]))

(def use-late [] (get-late))

(def late [] "late")

(define-syntax call-helper
  (syntax-rules [] [(call-helper x) (helper x)]))

(def helper [x] #("provider" x))
"""


    def test_unbound_name_is_the_origins(self):
        mod = self.user("(def read [absent] (get-absent))")
        with self.assertRaises(NameError) as caught:
            demand_call(mod.read, "arg")
        self.assertIn(
            "name 'absent' is not bound in module 'ext_provider'",
            str(caught.exception))


    def test_helper_defined_below(self):
        self.assertEqual(
            demand_call(vars(self.provider)["use-late"]), "late")
        mod = self.module("ext_late", """
        (import-from ext_provider compile/get-late)
        (def read [late] (get-late))
        """)
        self.assertEqual(demand_call(mod.read, None), "late")


    def test_raw_name_is_the_use_sites(self):
        mod = self.user("(def read [value] (raw-value))")
        self.assertEqual(demand_call(mod.read, "arg"), "arg")


    def test_head_the_origin_has_no_macro_for_is_a_call(self):
        mod = self.module("ext_heads", """
        (import-from ext_provider compile/call-helper)
        (define-syntax helper
          (syntax-rules [] [(helper x) "user macro"]))
        (var got (call-helper 1))
        """)
        self.assertEqual(mod.got, ("provider", 1))


    def test_overlay_name_is_the_use_sites(self):
        mod = self.module("ext_overlay", """
        (def read [value]
          (let-syntax local-get
              (syntax-rules [] [(local-get) value])
            (local-get)))
        """)
        self.assertEqual(demand_call(mod.read, "arg"), "arg")


    def test_module_level_names(self):
        mod = self.user("""
        (var got (get-value))
        (put-value "written")
        """)
        self.assertEqual(mod.got, "provider")
        self.assertEqual(self.provider.value, "written")


class TestKio(ExternsCase):


    def test_fresh_process(self):
        """
        A compiled module that uses another's macro imports that
        module when it loads
        """

        path = self.write("ext_kio", IMPORTS + dedent("""
        (define-syntax own
          (syntax-rules [] [(own) here]))
        (var here "own")
        (def read [value here] #((get-value) (own) value))
        (var top (let [[here 1]] #((get-value) (own))))
        """))
        compile_ki_file_to_kio(path, path[:-2] + 'kio', mod_name="ext_kio")

        code = (
            "import sys; sys.path.insert(0, sys.argv[1])\n"
            "import koskari\n"
            "from koskari.lib import demand_call\n"
            "import ext_kio\n"
            "assert ext_kio.__file__.endswith('.kio'), ext_kio.__file__\n"
            "print(demand_call(ext_kio.read, 1, 2), ext_kio.top)\n")
        done = subprocess.run(
            [sys.executable, "-c", code, self.tmpdir],
            capture_output=True, text=True)
        self.assertEqual(done.stderr, "")
        self.assertEqual(
            done.stdout.strip(),
            "('provider', 'own', 1) ('provider', 'own')")


# The end.
