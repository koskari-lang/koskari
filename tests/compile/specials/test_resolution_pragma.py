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
Tests for the resolution pragma system: KoskariPragma, CoffeePragma, SchemePragma.
"""


import pytest

from koskari.compile.pragma import ResolutionMode
from koskari.exceptions import CompilerError

from . import SpecialsTestCase


pytestmark = pytest.mark.phase_specials


# each wraps a body in a form that compiles it apart from the scope
# the form is written in
NESTED_FORMS = {
    'cond': "(cond [True {body}])",
    'begin': "(begin {body})",
    'while': "(while True {body} (break))",
    'try': "(try (begin {body}) (finally: None))",
}


VAR_IN_LET = """
(begin
  (var topping "pizza")
  ((lambda ()
     (let [[y 1]]
       {placed})
     topping)))
"""


GLOBAL_THEN_LET_WRITE = """
(begin
  (var drink "beer")
  ((lambda ()
     {placed}
     drink)))
"""


GLOBAL_IN_LET_THEN_LET_WRITE = """
(begin
  (var drink "beer")
  ((lambda ()
     (let [[y 1]]
       {placed})
     drink)))
"""


HANDLER_LEVEL_VAR = """
(begin
  (reset (shift k (begin (var topping "pizza") (k 1))))
  topping)
"""


class TestKoskariPragma(SpecialsTestCase):

    async def test_module_level_setq_with_explicit_pragma(self):
        """KoskariPragma: setq at top level works (same as default)"""
        src_str = """
        (begin
          (setq x 1)
          x)
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.KOSKARI)
        result = await expr()
        self.assertEqual(1, result)


    async def test_typo_in_nested_scope_raises_with_explicit_pragma(self):
        """KoskariPragma: setq to undeclared name inside function raises"""
        src_str = """
        ((lambda ()
           (setq mistyped 1)))
        """
        with self.assertRaises(CompilerError) as ctx:
            self.compile_expr(src_str, resolution_mode=ResolutionMode.KOSKARI)
        self.assertIn('mistyped', str(ctx.exception))
        self.assertIn('not declared', str(ctx.exception))


    async def test_undeclared_write_error_points_at_the_write(self):
        """KoskariPragma: the error carries the written name's position"""
        src_str = """
        ((lambda ()
           (setq mistyped 1)))
        """
        with self.assertRaises(CompilerError) as ctx:
            self.compile_expr(src_str, resolution_mode=ResolutionMode.KOSKARI)
        self.assertEqual(ctx.exception.position, (3, 9))


    async def test_undeclared_write_in_let_body_points_at_the_write(self):
        """KoskariPragma: a write inside an inline let scope is located too"""
        src_str = """
        ((lambda ()
           (let [[a 1]]
             (setq mistyped 2))))
        """
        with self.assertRaises(CompilerError) as ctx:
            self.compile_expr(src_str, resolution_mode=ResolutionMode.KOSKARI)
        self.assertEqual(ctx.exception.position, (4, 11))


class TestCoffeePragma(SpecialsTestCase):

    async def test_implicit_local_on_first_write(self):
        """CoffeePragma: setq without prior declare creates implicit local"""
        src_str = """
        ((lambda ()
           (setq x 1)
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        result = await expr()
        self.assertEqual(1, result)


    async def test_implicit_local_does_not_leak_to_module(self):
        """CoffeePragma: an implicit local declares nothing in the module"""
        src_str = """
        ((lambda ()
           (setq local_var 42)
           local_var))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        result = await expr()
        self.assertEqual(42, result)
        with self.assertRaises((KeyError, NameError)):
            vars(mod).deref('local_var')


    async def test_setq_inside_let_writes_the_function_declaration(self):
        """
        A name the function declares is written through a let, not
        shadowed by a fresh let-local
        """

        src_str = """
        ((lambda ()
           (var x 0)
           (let [[y 1]] (setq x y))
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertEqual(1, await expr())


    async def test_setq_inside_let_writes_a_parameter(self):
        src_str = """
        ((lambda (x)
           (let [[y 1]] (setq x y))
           x) 5)
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertEqual(1, await expr())


    async def test_setq_to_the_let_declaration_writes_the_let(self):
        src_str = """
        ((lambda ()
           (var y 0)
           (let [[y 1]] (setq y 2) y)))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertEqual(2, await expr())


    async def test_undeclared_write_inside_let_declares_in_the_let(self):
        """
        A first write is a declaration in the scope it is written in,
        so the name is not visible after the let
        """

        src_str = """
        ((lambda ()
           (let [[y 1]] (setq x y))
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        with self.assertRaises(NameError):
            await expr()


    async def test_write_inside_nested_lambda_goes_to_enclosing_declaration(
            self):
        src_str = """
        ((lambda ()
           (var x 0)
           ((lambda () (setq x 1)))
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertEqual(1, await expr())


    async def run_coffee(self, src_str):
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        return await expr(), mod


    def test_mode_is_named_coffee(self):
        self.assertIs(ResolutionMode("coffee"), ResolutionMode.COFFEE)


    def test_python_names_no_mode(self):
        with self.assertRaises(ValueError):
            ResolutionMode("python")


    async def test_write_crosses_two_lambdas(self):
        src_str = """
        ((lambda ()
           (var topping "pizza")
           ((lambda () ((lambda () (setq topping "beer")))))
           topping))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("beer", result)


    async def test_nearest_enclosing_declaration_takes_the_write(self):
        src_str = """
        ((lambda ()
           (var topping "pizza")
           (var seen None)
           (let [[topping "tacos"]]
             ((lambda () (setq topping "beer")))
             (setq seen topping))
           (cons seen topping)))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual(("beer", "pizza"), (result[0], result[1]))


    async def test_module_declaration_takes_no_write_from_a_function(self):
        src_str = """
        (begin
          (var topping "pizza")
          ((lambda () (setq topping "beer") topping)))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("beer", result)
        self.assertEqual("pizza", vars(mod).deref('topping'))


    async def test_declaration_later_in_enclosing_let_takes_the_write(self):
        """
        A declaration anywhere in an enclosing scope answers for a
        write inside it, the ones made after the inner scope closed
        included
        """

        src_str = """
        ((lambda ()
           (var seen None)
           (let [[a 1]]
             (let [[b 2]] (setq topping "beer"))
             (setq seen topping)
             (var topping "pizza"))
           seen))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("beer", result)


    async def test_first_write_later_in_enclosing_function_takes_the_write(
            self):
        src_str = """
        ((lambda ()
           (var eat (lambda () (setq topping "beer")))
           (setq topping "pizza")
           (eat)
           topping))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("beer", result)


    async def test_first_write_in_let_is_read_inside_the_let(self):
        src_str = """
        ((lambda ()
           (let [[y 1]] (setq x y) x)))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual(1, result)


    async def test_first_write_in_lambda_is_a_declaration_in_the_lambda(self):
        src_str = """
        ((lambda ()
           ((lambda () (setq x 1)))
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        with self.assertRaises(NameError):
            await expr()


    async def test_first_write_under_a_nested_form_in_a_let(self):
        src_str = """
        ((lambda ()
           (var seen None)
           (let [[y 1]]
             {placed}
             (setq seen topping))
           seen))
        """
        body = '(setq topping "beer") (setq topping "tacos")'
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                result, mod = await self.run_coffee(
                    src_str.format(placed=form.format(body=body)))
                self.assertEqual("tacos", result)


    async def test_global_declaration_after_a_write_is_an_error(self):
        src_str = """
        (begin
          (var drink "beer")
          ((lambda ()
             (setq drink "tacos")
             (define-global-values [drink])
             drink)))
        """
        with self.assertRaises(CompilerError) as ctx:
            self.compile_expr(
                src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertIn("cannot be both local and global", str(ctx.exception))


    async def test_global_declaration_after_a_write_under_a_nested_form(
            self):
        src_str = """
        (begin
          (var drink "beer")
          ((lambda ()
             {placed}
             drink)))
        """
        body = '(setq drink "tacos") (define-global-values [drink])'
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                with self.assertRaises(CompilerError) as ctx:
                    self.compile_expr(
                        src_str.format(placed=form.format(body=body)),
                        resolution_mode=ResolutionMode.COFFEE)
                self.assertIn(
                    "cannot be both local and global", str(ctx.exception))


    async def test_global_declaration_after_a_write_in_a_let_is_an_error(
            self):
        src_str = """
        (begin
          (var drink "beer")
          ((lambda ()
             (let [[y 1]]
               (setq drink "tacos")
               (define-global-values [drink]))
             drink)))
        """
        with self.assertRaises(CompilerError) as ctx:
            self.compile_expr(
                src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertIn("cannot be both local and global", str(ctx.exception))


    async def test_global_declaration_in_the_written_value_is_an_error(self):
        """
        The write is recorded ahead of its value, so a global
        declaration made inside the value comes after it
        """

        src_str = """
        (begin
          (var drink "beer")
          ((lambda ()
             (setq drink (begin (define-global-values [drink]) "tacos"))
             drink)))
        """
        with self.assertRaises(CompilerError) as ctx:
            self.compile_expr(
                src_str, resolution_mode=ResolutionMode.COFFEE)
        self.assertIn("cannot be both local and global", str(ctx.exception))


    async def test_global_declaration_after_a_write_at_module_level(self):
        src_str = """
        (begin
          (setq drink "tacos")
          (define-global-values [drink])
          drink)
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("tacos", result)


    async def test_global_declaration_ahead_of_a_write(self):
        src_str = """
        (begin
          (var drink "beer")
          ((lambda ()
             (define-global-values [drink])
             (setq drink "tacos")
             drink)))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("tacos", result)
        self.assertEqual("tacos", vars(mod).deref('drink'))


    async def test_write_ahead_of_the_var_goes_to_the_lets_declaration(self):
        src_str = VAR_IN_LET.format(
            placed='(setq topping "tacos") (var topping "beer")')
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("pizza", result)
        self.assertEqual("pizza", vars(mod).deref('topping'))


    async def test_module_level_let_write_leaves_module_declaration(self):
        src_str = """
        (begin
          (var side "pizza")
          (let [[y 1]] (setq side "beer"))
          side)
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("pizza", result)


    async def test_module_level_let_first_write_declares_in_the_let(self):
        src_str = """
        (begin
          (let [[y 1]] (setq side "tacos"))
          side)
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        with self.assertRaises(NameError):
            await expr()


    async def test_module_level_let_global_declaration_reaches_module(self):
        src_str = """
        (begin
          (var side "pizza")
          (let [[y 1]]
            {placed})
          side)
        """
        body = ('(define-global-values [side])'
                ' (let [[z 2]] (setq side "beer"))')
        forms = dict(NESTED_FORMS, own="{body}")
        for label, form in forms.items():
            with self.subTest(form=label):
                result, mod = await self.run_coffee(
                    src_str.format(placed=form.format(body=body)))
                self.assertEqual("beer", result)


    async def test_var_under_a_nested_form_is_the_lets_declaration(self):
        """
        A var made under a nested form inside a let declares in the
        let, and a write beside it stores there: the function gains no
        declaration of that name, so the name read after the let is
        the module's
        """

        body = '(var topping "beer") (setq topping "tacos")'
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                result, mod = await self.run_coffee(
                    VAR_IN_LET.format(placed=form.format(body=body)))
                self.assertEqual("pizza", result)


    async def test_var_under_a_nested_form_written_from_an_inner_let(self):
        body = ('(var topping "beer")'
                ' (let [[z 2]] (setq topping "tacos"))')
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                result, mod = await self.run_coffee(
                    VAR_IN_LET.format(placed=form.format(body=body)))
                self.assertEqual("pizza", result)


    async def test_global_declaration_under_a_nested_form_written_from_a_let(
            self):
        """
        A name declared global under a nested form is the module's for
        a write in a let inside that form
        """

        body = ('(define-global-values [drink])'
                ' (let [[y 1]] (setq drink "tacos"))')
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                result, mod = await self.run_coffee(
                    GLOBAL_THEN_LET_WRITE.format(
                        placed=form.format(body=body)))
                self.assertEqual("tacos", result)
                self.assertEqual("tacos", vars(mod).deref('drink'))


    async def test_global_declaration_under_a_nested_form_in_a_let(self):
        body = ('(define-global-values [drink])'
                ' (let [[z 2]] (setq drink "tacos"))')
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                result, mod = await self.run_coffee(
                    GLOBAL_IN_LET_THEN_LET_WRITE.format(
                        placed=form.format(body=body)))
                self.assertEqual("tacos", result)
                self.assertEqual("tacos", vars(mod).deref('drink'))


    async def test_var_at_the_lets_own_level_is_the_lets_declaration(self):
        src_str = VAR_IN_LET.format(
            placed='(var topping "beer") (setq topping "tacos")')
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("pizza", result)


    async def test_handler_level_var_at_module_level_declares_in_the_module(
            self):
        """
        A var at a shift handler's own level is declared in the scope
        the handler is written in; with no scope around it, that is
        the module
        """

        result, mod = await self.run_coffee(HANDLER_LEVEL_VAR)
        self.assertEqual("pizza", result)
        self.assertEqual("pizza", vars(mod).deref('topping'))


    async def test_read_of_an_undeclared_name_is_the_modules(self):
        src_str = """
        (begin
          (var topping "pizza")
          ((lambda () topping)))
        """
        result, mod = await self.run_coffee(src_str)
        self.assertEqual("pizza", result)


    async def test_read_ahead_of_the_first_write_finds_no_value(self):
        src_str = """
        (begin
          (var topping "pizza")
          ((lambda ()
             (var seen topping)
             (setq topping "beer")
             seen)))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.COFFEE)
        with self.assertRaises(NameError):
            await expr()


class TestKoskariPragmaNestedForms(SpecialsTestCase):

    async def test_var_under_a_nested_form_is_the_lets_declaration(self):
        body = '(var topping "beer") (setq topping "tacos")'
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                expr, mod = self.compile_expr(
                    VAR_IN_LET.format(placed=form.format(body=body)),
                    resolution_mode=ResolutionMode.KOSKARI)
                self.assertEqual("pizza", await expr())


    async def test_global_declaration_under_a_nested_form_written_from_a_let(
            self):
        body = ('(define-global-values [drink])'
                ' (let [[y 1]] (setq drink "tacos"))')
        for label, form in NESTED_FORMS.items():
            with self.subTest(form=label):
                expr, mod = self.compile_expr(
                    GLOBAL_THEN_LET_WRITE.format(
                        placed=form.format(body=body)),
                    resolution_mode=ResolutionMode.KOSKARI)
                self.assertEqual("tacos", await expr())
                self.assertEqual("tacos", vars(mod).deref('drink'))


    async def test_write_in_lambda_goes_to_enclosing_declaration(self):
        src_str = """
        ((lambda ()
           (var x 0)
           ((lambda () (setq x 1)))
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.KOSKARI)
        self.assertEqual(1, await expr())


    async def test_read_ahead_of_the_var_finds_no_value(self):
        src_str = """
        (begin
          (var topping "pizza")
          ((lambda ()
             (var seen topping)
             (var topping "beer")
             seen)))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.KOSKARI)
        with self.assertRaises(NameError):
            await expr()


    async def test_handler_level_var_at_module_level_declares_in_the_module(
            self):
        expr, mod = self.compile_expr(
            HANDLER_LEVEL_VAR, resolution_mode=ResolutionMode.KOSKARI)
        self.assertEqual("pizza", await expr())
        self.assertEqual("pizza", vars(mod).deref('topping'))


class TestSchemePragma(SpecialsTestCase):

    async def test_unsatisfied_write_promotes_to_global(self):
        """SchemePragma: setq to undeclared name in lambda compiles and runs"""
        src_str = """
        ((lambda ()
           (setq x 1)
           x))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.SCHEME)
        result = await expr()
        self.assertEqual(1, result)


    async def test_implicit_global_write_leaks_to_module(self):
        """SchemePragma: unsatisfied write in lambda creates module binding"""
        src_str = """
        ((lambda ()
           (setq scheme_global 42)
           scheme_global))
        """
        expr, mod = self.compile_expr(
            src_str, resolution_mode=ResolutionMode.SCHEME)
        result = await expr()
        self.assertEqual(42, result)
        self.assertEqual(42, vars(mod).deref('scheme_global'))


# The end.
