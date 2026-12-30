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
Integration tests for define with syntax and macro transformers.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import pytest

from koskari.compile import Compiler
from koskari.exceptions import CompilerError, SpecialError, SyntaxMatchError
from koskari.lib import build_list, build_tuple, cons, nil, symbol
from koskari.syntax import Syntax, build_macro, build_special, build_syntax
from tests.dis.dis import dis

from . import SpecialsTestCase


pytestmark = pytest.mark.phase_specials


class DefineSyntaxCompileHelpers(SpecialsTestCase):

    def compile_expr(self, src_str, **defns):
        defns.setdefault('build-syntax', build_syntax)
        defns.setdefault('build-macro', build_macro)
        defns.setdefault('build-special', build_special)
        return super().compile_expr(src_str, **defns)


    def compile_to_code(
            self, src_str, lineno=1,
            resolution_mode=None, resolution_instance=None,
            **defns):

        defns.setdefault('build-syntax', build_syntax)
        defns.setdefault('build-macro', build_macro)
        defns.setdefault('build-special', build_special)
        return super().compile_to_code(
            src_str, lineno=lineno,
            resolution_mode=resolution_mode,
            resolution_instance=resolution_instance,
            **defns)


class TestCompileSyntaxRules(DefineSyntaxCompileHelpers):

    async def test_compile_syntax_rules_unless_macro(self):
        src_str = """
        (define unless
          (syntax-rules unless [else:]
            [(unless test body ... else: alt)
             (cond [test alt] [else: (begin body ...)])]
            [(unless test body ...)
             (cond [test None] [else: (begin body ...)])]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        defn = {'compile/unless': vars(mod)['unless']}

        src_str = """
        (begin
          (unless True 10)
          (unless False 40))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(40, result)


    async def test_compile_syntax_rules_compound_ellipsis_example_to_list(self):
        """
        ``(example fn (a b) ...)`` / ``(#list (fn a b) ...)`` repeats a compound
        template fragment; use-site expands to ``(#list (+ 1 2) ...)`` and
        evaluates like ``#[3 7 300 4]`` (``#list`` of those sums).
        """

        src_str = """
        (define example
          (syntax-rules example [#list]
            [(example fn (a b) ...)
             (#list (fn a b) ...)]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        defn = {
            'compile/example': vars(mod)['example'],
            '#list': build_list,
        }

        src_str = """
        (example + (1 2) (3 4) (100 200) (5 -1))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual([3, 7, 300, 4], list(result))


    async def test_compile_syntax_rules_nested_ellipsis_to_list(self):
        """
        ``(grouped (a b ...) ...)`` / ``(#list (#list a b ...) ...)`` carries a
        rank-2 variable ``b`` under two ellipses; the use-site
        ``(grouped (1 2 3) (4 5))`` reconstructs the grouping as nested
        ``#list`` values.
        """

        src_str = """
        (define grouped
          (syntax-rules grouped [#list]
            [(grouped (a b ...) ...)
             (#list (#list a b ...) ...)]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        defn = {
            'compile/grouped': vars(mod)['grouped'],
            '#list': build_list,
        }

        src_str = """
        (grouped (1 2 3) (4 5))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(
            [[1, 2, 3], [4, 5]], [list(g) for g in result])


    async def test_compile_syntax_rules_pair_under_two_ellipses(self):
        """
        ``(k (a b) ...) ...`` captures the pair's variables under two
        ellipses; the template rebuilds every pair inside every group
        """

        src_str = """
        (define keyed
          (syntax-rules keyed [#list #tuple]
            [(keyed (k (a b) ...) ...)
             (#list (#list k (#tuple a b) ...) ...)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/keyed': vars(mod)['keyed'],
            '#list': build_list,
            '#tuple': build_tuple,
        }

        src_str = """
        (keyed ("x" (1 2) (3 4)) ("y" (5 6)))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual(
            [["x", (1, 2), (3, 4)], ["y", (5, 6)]],
            [list(g) for g in result])


    async def test_compile_syntax_rules_bare_pair_under_two_ellipses(self):
        src_str = """
        (define pairs
          (syntax-rules pairs [#list #tuple]
            [(pairs ((a b) ...) ...)
             (#list (#list (#tuple a b) ...) ...)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/pairs': vars(mod)['pairs'],
            '#list': build_list,
            '#tuple': build_tuple,
        }

        src_str = """
        (pairs ((1 2) (3 4)) ((5 6)))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual(
            [[(1, 2), (3, 4)], [(5, 6)]], [list(g) for g in result])


    async def test_compile_syntax_rules_empty_group_keeps_sibling_columns(self):
        """
        A group that matches its inner ellipsis zero times contributes an
        empty column; the other groups keep their pairs
        """

        src_str = """
        (define groups
          (syntax-rules groups [#list #tuple]
            [(groups (g (k v) ...) ...)
             (#list (#tuple 'g (#list (#tuple 'k v) ...)) ...)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/groups': vars(mod)['groups'],
            '#list': build_list,
            '#tuple': build_tuple,
        }

        src_str = """
        (groups (a (x 1) (y 2)) (b) (c (z 3)))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual(
            [("a", [("x", 1), ("y", 2)]), ("b", []), ("c", [("z", 3)])],
            [(str(g), [(str(k), v) for k, v in pairs])
             for g, pairs in result])


    async def test_compile_syntax_rules_no_matching_rule_raises(self):
        src_str = """
        (define only-one
          (syntax-rules only-one []
            [(only-one x) x]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/only-one': vars(mod)['only-one']}

        src_str = """
        (only-one 1 2)
        """
        with self.assertRaises(Exception):
            self.compile_expr(src_str, **defn)


class TestCoreTypesAreNotModuleNames(DefineSyntaxCompileHelpers):

    async def test_module_binding_of_symbol_does_not_reach_the_rule(self):
        # the head of every rule is a symbol test; it is a core type
        # test and reads nothing from the module, so a module that binds
        # symbol to something else, before or after the definition,
        # still expands the macro
        src_str = """
        (begin
          (define symbol 5)
          (define pick (syntax-rules pick [] [(pick x) x]))
          (define [pair x] False))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/pick': vars(mod)['pick']}
        expr, mod = self.compile_expr("(pick 42)", **defn)
        self.assertEqual(42, await expr())


class TestRulePatternValidation(DefineSyntaxCompileHelpers):

    async def test_zero_width_repeat_is_refused_at_definition(self):
        # a repeat whose element may match nothing would never advance;
        # the definition refuses it, not the first use
        src_str = """
        (define m
          (syntax-match m
            [(m (REPEAT xs (OPTIONAL (VALUE e)) min: 0)) 1]))
        """
        with self.assertRaises(CompilerError) as caught:
            self.compile_expr(src_str)
        self.assertIn("REPEAT", str(caught.exception))


    def test_core_refusals_at_definition(self):
        # each pattern the matcher core refuses is refused where the
        # rule is written, as a SpecialError at the pattern
        for head in ("syntax-match", "macro-match", "special-match"):
            for pattern in (
                    "(m (FORM a (LITERAL (1 2))))",
                    "(m (ONEOF a (LITERAL (1 2))))",
                    "(m (FORM a (NOT (VALUE x))))",
                    "(m (FORM a (REST r) (REPEAT xs (VALUE e) min: 0)))",
                    "(m (REPEAT xs (VALUE x) min: 70000))"):
                src_str = f"(define m ({head} m [{pattern} 1]))"
                with self.assertRaises(SpecialError, msg=src_str):
                    self.compile_expr(src_str)


    def test_rule_dialect_refusals_at_definition(self):
        # a pattern the rule dialect refuses is refused where the rule
        # is written, as a SpecialError at the pattern
        for src_str in (
                "(define m (syntax-rules m [] [(m a (a ...)) 1]))",
                "(define m (macro-rules m [] [(m a (a ...)) 1]))",
                "(define m (special-rules m [] [(c (m a (a ...))) 1]))"):
            with self.assertRaises(SpecialError, msg=src_str):
                self.compile_expr(src_str)


    async def test_symbol_literals_argument_is_one_literal(self):
        for head, rule in (
                ("syntax-rules", "[(m beer x) x]"),
                ("macro-rules", "[(m beer x) x]"),
                ("special-rules", "[(c (m beer x)) x.datum]")):
            expr, mod = self.compile_expr(f"(define m ({head} m beer {rule}))")
            await expr()
            defn = {'compile/m': vars(mod)['m']}
            expr, mod = self.compile_expr("(m beer 42)", **defn)
            self.assertEqual(42, await expr(), msg=head)
            with self.assertRaises(CompilerError, msg=head):
                self.compile_expr("(m tacos 42)", **defn)


    def test_name_bound_twice_is_refused_at_definition(self):
        for pattern in ("(m (VALUE x) (VALUE x))",
                        "(m (ONEOF (VALUE x) 1) (VALUE x))"):
            src_str = f"(define m (syntax-match m [{pattern} 1]))"
            with self.assertRaises(SpecialError, msg=src_str):
                self.compile_expr(src_str)


class TestRepeatedVariableInEllipsis(DefineSyntaxCompileHelpers):

    async def test_repeated_variable_binds_per_iteration(self):
        # (a a) under an ellipsis: the second a is a SAME of the
        # iteration's own a, not of an outer one
        src_str = """
        (define m
          (syntax-rules m []
            [(m (a a) ...) (quote (a ...))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}
        expr, mod = self.compile_expr("(m (1 1) (2 2))", **defn)
        self.assertEqual(cons(1, 2, nil), await expr())
        with self.assertRaises(CompilerError):
            self.compile_expr("(m (1 2))", **defn)


class TestCompileMacroRules(DefineSyntaxCompileHelpers):

    async def test_compile_macro_rules_identity(self):
        src_str = """
        (define ident
          (macro-rules ident []
            [(ident x) x]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        defn = {'compile/ident': vars(mod)['ident']}

        src_str = """
        (ident 42)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


    async def test_compile_macro_rules_ellipsis_repeat_to_list(self):
        """
        ``macro-rules`` must bind ``xs ...`` to the pattern variable ``xs`` (not
        an internal gensym) and pass repeat captures so the macro body can
        splice them (e.g. ``(#list ,@xs)``). Regression for
        ``function-compose``-style macros that iterate ``reverse`` over
        the repeated forms.
        """

        src_str = """
        (define ellipsis-repro
          (macro-rules ellipsis-repro []
            [(ellipsis-repro xs ...)
             `(#list ,@xs)]))
        """
        expr, mod = self.compile_expr(src_str, print=print)
        dis(expr.code)

        await expr()
        defn = {
            'compile/ellipsis-repro': vars(mod)['ellipsis-repro'],
            '#list': build_list,
        }

        src_str = """
        (ellipsis-repro 1 2 3)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual([1, 2, 3], list(result))


    async def test_compile_macro_rules_pair_under_ellipsis(self):
        """
        ``(a b) ...`` binds each of the pair's variables to a list, one
        entry per iteration, the way a repeated symbol does
        """

        src_str = """
        (define pairs
          (macro-rules pairs []
            [(pairs (a b) ...)
             `(#list ,@a ,@b)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/pairs': vars(mod)['pairs'],
            '#list': build_list,
        }

        src_str = """
        (pairs (1 2) (3 4))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual([1, 3, 2, 4], list(result))


    async def test_compile_special_rules_pair_under_ellipsis(self):
        """
        A special arm gets the pair's variables as lists of the captured
        datums, one entry per iteration
        """

        src_str = """
        (define pairs
          (special-rules pairs []
            [(c (pairs (a b) ...))
             `(#list ,(len a) ,(len b) ,(attr (item b 1) datum))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/pairs': vars(mod)['pairs'],
            '#list': build_list,
        }

        src_str = """
        (pairs (1 2) (3 4))
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual([2, 2, 4], list(result))


    async def test_compile_macro_rules_pair_under_ellipsis_zero_times(self):
        """
        A pair sub-pattern matched zero times still binds each of its
        variables, to an empty list, the way a repeated symbol does
        """

        src_str = """
        (define pairs
          (macro-rules pairs []
            [(pairs (a b) ...)
             `(#list ,@a ,@b)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/pairs': vars(mod)['pairs'],
            '#list': build_list,
        }

        src_str = """
        (pairs)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual([], list(result))


    async def test_compile_macro_rules_nested_ellipsis_zero_times(self):
        """
        A variable under an inner ellipsis is a formal of the arm and
        arrives as an empty list when the outer ellipsis matched zero
        times
        """

        src_str = """
        (define mb
          (macro-rules mb []
            [(mb (a b ...) ...)
             `(#list ,(len a) ,(len b))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/mb': vars(mod)['mb'],
            '#list': build_list,
            'len': len,
        }

        expr, mod = self.compile_expr("(mb (1 2 3) (4 5))", **defn)
        self.assertEqual([2, 2], list(await expr()))
        expr, mod = self.compile_expr("(mb)", **defn)
        self.assertEqual([0, 0], list(await expr()))


    async def test_compile_special_rules_pair_under_ellipsis_zero_times(self):
        """
        A special arm gets a pair sub-pattern's variables as empty lists
        when the pair matched zero times
        """

        src_str = """
        (define pairs
          (special-rules pairs []
            [(c (pairs (a b) ...))
             `(#list ,(len a) ,(len b))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/pairs': vars(mod)['pairs'],
            '#list': build_list,
        }

        src_str = """
        (pairs)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual([0, 0], list(result))


    async def test_compile_macro_rules_pair_under_two_ellipses_empty_group(self):
        """
        Under two ellipses, a group with no pairs contributes an empty
        inner list for each variable, so the outer list keeps one entry
        per group
        """

        src_str = """
        (define pairs
          (macro-rules pairs []
            [(pairs ((a b) ...) ...)
             `(#list ,(len a) ,(len (item a 1)))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {
            'compile/pairs': vars(mod)['pairs'],
            '#list': build_list,
        }

        src_str = """
        (pairs ((1 2)) ())
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual([2, 0], list(result))


class TestMatchIsAPlainPatternSymbol(DefineSyntaxCompileHelpers):
    """
    The word match carries no meaning inside a RULE pattern, so a rule
    may use it as a pattern variable in any position, the head included
    """

    async def test_syntax_rules_pattern_headed_match(self):
        src_str = """
        (define m
          (syntax-rules m []
            [(match a b) (#tuple a b)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1 2)", **defn)
        self.assertEqual((1, 2), await expr())

    async def test_macro_rules_pattern_headed_match(self):
        src_str = """
        (define m
          (macro-rules m []
            [(match a b) `(#tuple ,a ,b)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1 2)", **defn)
        self.assertEqual((1, 2), await expr())


class TestHeadBindsTheInvokedSymbol(DefineSyntaxCompileHelpers):
    """
    The head of a rule pattern is a formal of a procedural arm, bound
    to the symbol the macro was invoked as, in the RULE and the MATCH
    dialect alike
    """

    async def test_macro_rules_head_formal(self):
        src_str = """
        (define m
          (macro-rules m []
            [(m x) `(quote ,m)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1)", **defn)
        self.assertEqual(symbol('m'), await expr())


    async def test_macro_match_head_formal(self):
        src_str = """
        (define m
          (macro-match m
            [(m (VALUE x)) `(quote ,m)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1)", **defn)
        self.assertEqual(symbol('m'), await expr())


class TestDottedRulePatterns(DefineSyntaxCompileHelpers):
    """
    A dotted RULE pattern binds its tail symbol to the remaining
    elements as a list, and a dotted template splices it back; a tail
    of any other shape is refused at definition
    """

    async def test_syntax_rules_dotted_tail(self):
        src_str = """
        (define m
          (syntax-rules m []
            [(m a . rest) (#tuple a (quote rest))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1 2 3)", **defn)
        a, rest = await expr()
        self.assertEqual(a, 1)
        self.assertEqual([2, 3], list(rest.unpack()))

        expr, mod = self.compile_expr("(m 1)", **defn)
        a, rest = await expr()
        self.assertEqual(a, 1)
        self.assertIs(rest, nil)

    async def test_dotted_template_splices_the_tail(self):
        src_str = """
        (define m
          (syntax-rules m []
            [(m a . rest) (#tuple a . rest)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1 2 3)", **defn)
        self.assertEqual((1, 2, 3), await expr())

    async def test_macro_rules_dotted_tail(self):
        src_str = """
        (define m
          (macro-rules m []
            [(m a . rest) `(#tuple ,a ,@rest)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/m': vars(mod)['m']}

        expr, mod = self.compile_expr("(m 1 2 3)", **defn)
        self.assertEqual((1, 2, 3), await expr())

    async def test_non_symbol_tail_is_refused(self):
        src_str = """
        (define m
          (syntax-rules m []
            [(m a . 5) a]))
        """
        with self.assertRaises(Exception) as caught:
            expr, mod = self.compile_expr(src_str)
            await expr()
        self.assertIn("dotted", str(caught.exception))


class TestCompileSyntaxMatch(DefineSyntaxCompileHelpers):

    async def test_compile_syntax_match_value_pattern(self):
        src_str = """
        (define double
          (syntax-match double
            [(double (VALUE x)) (+ x x)]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        defn = {'compile/double': vars(mod)['double']}

        src_str = """
        (double 21)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


    async def test_compile_syntax_match_repeat_value_elem_and_min_count_kwarg(self):
        src_str = """
        (define zot
          (syntax-match zot
            [(zot (REPEAT xs (VALUE e) min: 0)) (+ 1 1)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/zot': vars(mod)['zot']}

        src_str = """
        (zot)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual(2, result)


    async def test_compile_syntax_match_repeat_literal_elem_and_min_count_kwarg(self):
        src_str = """
        (define zot
          (syntax-match zot
            [(zot (REPEAT ys (LITERAL hello) min: 1)) (+ 1 1)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/zot': vars(mod)['zot']}

        src_str = """
        (zot hello)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual(2, result)


    async def test_compile_syntax_match_extern_named_match_subject(self):
        # a TYPE extern spelled match-subject reads the module's binding,
        # not the subject the rule's matcher function takes
        src_str = """
        (begin
          (define match-subject int)
          (define ext
            (syntax-match ext
              [(ext (TYPE match-subject)) "int-arm"]
              [(ext (VALUE y)) "other-arm"])))
        """
        expr, mod = self.compile_expr(src_str, int=int)
        await expr()
        defn = {'compile/ext': vars(mod)['ext']}

        expr, mod = self.compile_expr("(ext 7)", **defn)
        self.assertEqual("int-arm", await expr())

        expr, mod = self.compile_expr('(ext "s")', **defn)
        self.assertEqual("other-arm", await expr())


class TestCompileMacroMatch(DefineSyntaxCompileHelpers):

    async def test_compile_macro_match_value_pattern(self):
        src_str = """
        (define ident
          (macro-match ident
            [(ident (VALUE x)) x]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        defn = {'compile/ident': vars(mod)['ident']}

        src_str = """
        (ident 42)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


    async def test_compile_macro_match_repeat_literal_elem_and_min_count_kwarg(self):
        src_str = """
        (define zot
          (macro-match zot
            [(zot (REPEAT ys (LITERAL hello) min: 1)) (+ 1 1)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/zot': vars(mod)['zot']}

        src_str = """
        (zot hello)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        result = await expr()
        self.assertEqual(2, result)


    async def test_compile_macro_match_tail_slot_absent_is_none(self):
        """
        A slot that did not fire arrives as None: the formals are the
        pattern's slots with a None default, not required positionals
        """

        src_str = """
        (define tailed
          (macro-match tailed
            [(tailed (VALUE a) (TAIL rest))
             `(#list ,a.datum ,(is rest None))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/tailed': vars(mod)['tailed'], '#list': build_list}

        expr, mod = self.compile_expr("(tailed 1)", **defn)
        self.assertEqual([1, True], list(await expr()))

        expr, mod = self.compile_expr("(tailed 1 2 3)", **defn)
        self.assertEqual([1, False], list(await expr()))


    async def test_compile_macro_match_bindings_slot_is_one_formal(self):
        """
        BINDINGS claims its slot in both of its branches; the arm gets it
        once
        """

        src_str = """
        (define bound
          (macro-match bound
            [(bound (BINDINGS bs) (VALUE a))
             `(#list ,(len bs) ,a.datum)]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/bound': vars(mod)['bound'], '#list': build_list}

        expr, mod = self.compile_expr("(bound ((x 1) (y 2)) 3)", **defn)
        self.assertEqual([2, 3], list(await expr()))


class TestCompileSpecialRules(DefineSyntaxCompileHelpers):

    async def test_compile_special_rules_identity(self):
        src_str = """
        (define ident
          (special-rules ident []
            [(c (ident x)) x.datum]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        ident = vars(mod)['ident']
        self.assertIsInstance(ident, Syntax)
        defn = {'compile/ident': ident}

        src_str = """
        (ident 42)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


    async def test_compile_special_rules_bare_symbol_inner_pattern(self):
        # Bare inner x binds the whole source form (ident 42); returning x
        # would re-expand forever. Take the argument with (car (cdr x)).

        src_str = """
        (define ident
          (special-rules ident []
            [(c x) (car (cdr x.datum))]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        ident = vars(mod)['ident']
        self.assertIsInstance(ident, Syntax)
        defn = {'compile/ident': ident}

        src_str = """
        (ident 42)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


class TestCompileSpecialMatch(DefineSyntaxCompileHelpers):

    async def test_compile_special_match_value_pattern(self):
        src_str = """
        (define ident
          (special-match ident
            [(compiler (ident (VALUE x)))
             x.datum]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        ident = vars(mod)['ident']
        self.assertIsInstance(ident, Syntax)
        defn = {'compile/ident': ident}

        src_str = """
        (ident 42)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


    async def test_compile_special_match_tail_slot_absent_is_none(self):
        src_str = """
        (define tailed
          (special-match tailed
            [(compiler (tailed (VALUE a) (TAIL rest)))
             `(#list ,a.datum ,(is rest None))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/tailed': vars(mod)['tailed'], '#list': build_list}

        expr, mod = self.compile_expr("(tailed 1)", **defn)
        self.assertEqual([1, True], list(await expr()))

        expr, mod = self.compile_expr("(tailed 1 2 3)", **defn)
        self.assertEqual([1, False], list(await expr()))


    async def test_compile_special_match_bare_symbol_inner_pattern(self):
        # Same as test_compile_special_rules_bare_symbol_inner_pattern:
        # full-form bind; expand to the operand, not the whole form.

        src_str = """
        (define ident
          (special-match ident
            [(c x)
             (car (cdr x.datum))]))
        """
        expr, mod = self.compile_expr(src_str)
        dis(expr.code)

        await expr()
        ident = vars(mod)['ident']
        self.assertIsInstance(ident, Syntax)
        defn = {'compile/ident': ident}

        src_str = """
        (ident 42)
        """
        expr, mod = self.compile_expr(src_str, **defn)
        dis(expr.code)

        result = await expr()
        self.assertEqual(42, result)


class TestRuleLevelMatcherHeads(DefineSyntaxCompileHelpers):
    """
    A registered matcher head at the top of a rule is that matcher,
    with or without a slot name as its first argument
    """

    async def define_h(self, kind, rule):
        src_str = f"(define h ({kind} h {rule}))"
        expr, mod = self.compile_expr(src_str, str=str)
        await expr()
        return {'compile/h': vars(mod)['h']}


    async def use(self, defn, src_str):
        expr, mod = self.compile_expr(src_str, **defn)
        return await expr()


    async def test_anonymous_list(self):
        defn = await self.define_h(
            "syntax-match", "[(h (LIST (SYMBOL k))) (quote k)]")
        self.assertIs(symbol("a"), await self.use(defn, "(h (a))"))
        with self.assertRaises(SyntaxMatchError):
            self.compile_expr("(h LIST a)", **defn)


    async def test_anonymous_optional(self):
        defn = await self.define_h(
            "syntax-match",
            "[(h (VALUE a) (OPTIONAL (VALUE b))) a]")
        self.assertEqual(1, await self.use(defn, "(h 1)"))
        self.assertEqual(1, await self.use(defn, "(h 1 2)"))


    async def test_anonymous_oneof(self):
        defn = await self.define_h(
            "syntax-match",
            "[(h (ONEOF (KEYWORD k) (SYMBOL s))) \"matched\"]")
        self.assertEqual("matched", await self.use(defn, "(h foo)"))
        self.assertEqual("matched", await self.use(defn, "(h a:)"))


    async def test_unnamed_repeat(self):
        defn = await self.define_h(
            "syntax-match", "[(h (REPEAT (VALUE e))) (quote (e ...))]")
        self.assertEqual(cons(1, 2, nil), await self.use(defn, "(h 1 2)"))


    async def test_literal(self):
        defn = await self.define_h(
            "syntax-match", "[(h (LITERAL 5)) \"five\"]")
        self.assertEqual("five", await self.use(defn, "(h 5)"))
        with self.assertRaises(SyntaxMatchError):
            self.compile_expr("(h 6)", **defn)


    async def test_bare_rest(self):
        defn = await self.define_h(
            "syntax-match", "[(h (VALUE a) (REST)) a]")
        self.assertEqual(1, await self.use(defn, "(h 1 2 3)"))


    async def test_test_any(self):
        defn = await self.define_h(
            "syntax-match", "[(h (TEST_ANY)) \"any\"]")
        self.assertEqual("any", await self.use(defn, "(h 1)"))


    async def test_anonymous_match(self):
        defn = await self.define_h(
            "syntax-match", "[(h (MATCH (SYMBOL k))) (quote k)]")
        self.assertIs(symbol("a"), await self.use(defn, "(h a)"))


    async def test_macro_match_anonymous_list(self):
        defn = await self.define_h(
            "macro-match", "[(h (LIST (SYMBOL k))) (str k.datum)]")
        self.assertEqual("a", await self.use(defn, "(h (a))"))


    async def test_special_match_anonymous_list(self):
        defn = await self.define_h(
            "special-match",
            "[(compiler (h (LIST (SYMBOL k)))) (str k.datum)]")
        self.assertEqual("a", await self.use(defn, "(h (a))"))


    def test_malformed_head_is_refused_at_definition(self):
        for pattern in (
                "(h (VALUE 1))",
                "(h (NOT (SYMBOL s)) (VALUE v))",
                "(h (LITERAL 1 2))"):
            src_str = f"(define h (syntax-match h [{pattern} 1]))"
            with self.assertRaises(SpecialError, msg=src_str) as caught:
                self.compile_expr(src_str)
            self.assertIn(
                "invalid rule pattern", str(caught.exception), msg=src_str)


class TestExpansionCycleGuard(DefineSyntaxCompileHelpers):
    """
    The full_compile rewrite loop detects macro-expansion cycles by
    form equality and stops divergent growth at the settling limit,
    raising CompilerError instead of spinning
    """

    async def define_macro(self, src_str, name):
        expr, mod = self.compile_expr(src_str)
        await expr()
        return vars(mod)[name]

    async def test_self_expansion_cycle(self):
        spin = await self.define_macro("""
        (define spin
          (syntax-rules spin []
            [(spin x) (spin x)]))
        """, 'spin')

        with self.assertRaises(CompilerError) as caught:
            self.compile_expr("(spin 1)", **{'compile/spin': spin})

        self.assertIn("macro expansion cycle", str(caught.exception))
        self.assertIn("(spin 1)", str(caught.exception))

    async def test_self_expansion_cycle_with_a_keyword(self):
        spin = await self.define_macro("""
        (define spin
          (syntax-rules spin []
            [(spin k: x) (spin k: x)]))
        """, 'spin')

        with self.assertRaises(CompilerError) as caught:
            self.compile_expr("(spin k: 1)", **{'compile/spin': spin})

        self.assertIn("macro expansion cycle", str(caught.exception))

    async def test_two_step_cycle(self):
        spin = await self.define_macro("""
        (define spin
          (syntax-rules spin []
            [(spin x) (-'spun x)]))
        """, 'spin')
        spun = await self.define_macro("""
        (define spun
          (syntax-rules spun []
            [(spun x) (-'spin x)]))
        """, 'spun')

        defns = {'compile/spin': spin, 'compile/spun': spun}
        with self.assertRaises(CompilerError) as caught:
            self.compile_expr("(spin 1)", **defns)

        message = str(caught.exception)
        self.assertIn("macro expansion cycle", message)
        self.assertIn("(spin 1)", message)
        self.assertIn("(spun 1)", message)

    async def test_growing_expansion_hits_limit(self):
        grow = await self.define_macro("""
        (define grow
          (syntax-rules grow []
            [(grow x) (grow (grow x))]))
        """, 'grow')

        with self.assertRaises(CompilerError) as caught:
            self.compile_expr("(grow 1)", **{'compile/grow': grow})

        self.assertIn("did not settle", str(caught.exception))

    def test_rewrite_limit_bounds_chain(self):
        compiler = Compiler("<unittest>", None)
        compiler.rewrite_limit = 3
        seen = [cons(symbol("a"), i, nil) for i in range(3)]

        with self.assertRaises(CompilerError) as caught:
            compiler.check_rewrite_cycle(seen, cons(symbol("b"), nil))

        self.assertIn("did not settle", str(caught.exception))

    def test_rewrite_limit_zero_is_unlimited(self):
        compiler = Compiler("<unittest>", None)
        compiler.rewrite_limit = 0
        seen = [cons(symbol("a"), i, nil) for i in range(100)]

        compiler.check_rewrite_cycle(seen, cons(symbol("b"), nil))

        with self.assertRaises(CompilerError):
            compiler.check_rewrite_cycle(seen, cons(symbol("a"), 42, nil))

    async def test_settling_expansion_still_compiles(self):
        twice = await self.define_macro("""
        (define twice
          (syntax-rules twice []
            [(twice x) (+ x x)]))
        """, 'twice')

        expr, mod = self.compile_expr(
            "(twice 21)", **{'compile/twice': twice})
        result = await expr()
        self.assertEqual(42, result)


class TestTemplateEllipsisEscape(DefineSyntaxCompileHelpers):
    """
    A template writes a literal ellipsis as (... TEMPLATE): everything
    inside transcribes with its ellipses untouched, so a macro can
    define a macro. An ellipsis that follows an element naming no
    pattern variable is an error, never an empty expansion
    """

    async def test_macro_defining_macro_keeps_inner_ellipses(self):
        src_str = """
        (define def-lister
          (syntax-rules def-lister []
            [(def-lister name)
             (define name
               (... (syntax-rules name []
                      [(name args ...) (#list args ...)])))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/def-lister': vars(mod)['def-lister']}

        expr, mod = self.compile_expr("(def-lister lst)", **defn)
        await expr()
        defn['compile/lst'] = vars(mod)['lst']

        expr, mod = self.compile_expr("#((lst) (lst 1 2 3))", **defn)
        self.assertEqual(([], [1, 2, 3]), await expr())


    async def test_escaped_ellipsis_alone(self):
        src_str = """
        (define dots
          (syntax-rules dots []
            [(dots) (quote (... ...))]))
        """
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {'compile/dots': vars(mod)['dots']}
        expr, mod = self.compile_expr("(dots)", **defn)
        self.assertIs(Ellipsis, await expr())


    async def test_uncontrolled_ellipsis_is_an_error(self):
        src_str = """
        (define bad
          (syntax-rules bad []
            [(bad b) (#list (b 1) ...)]))
        """
        with self.assertRaises(CompilerError) as caught:
            self.compile_expr(src_str)
        self.assertIn("ellipsis", str(caught.exception))


class TestTemplateEllipsisDepth(DefineSyntaxCompileHelpers):
    """
    A template ellipsis must follow an element holding a pattern
    variable captured under at least one more ellipsis than the
    template depth it sits at. Any other is refused when the syntax is
    defined, whether or not the arm is ever used. A variable bound as a
    sequence by a non-final ellipsis or a dotted tail splices
    """

    def assert_refused(self, src_str, line):
        with self.assertRaises(CompilerError) as caught:
            self.compile_expr(src_str)
        self.assertIn("ellipsis", str(caught.exception))
        self.assertEqual(line, caught.exception.line)


    async def define_and_expand(self, src_str, name, use_str):
        expr, mod = self.compile_expr(src_str)
        await expr()
        defn = {f'compile/{name}': vars(mod)[name]}
        expr, mod = self.compile_expr(use_str, **defn)
        return await expr()


    def test_single_form_variable_is_refused(self):
        self.assert_refused("""
        (define sp
          (syntax-rules sp []
            [(sp x) (quote (got x ...))]))
        """, 4)


    def test_unused_arm_is_refused(self):
        self.assert_refused("""
        (define sp
          (syntax-rules sp []
            [(sp) 1]
            [(sp x) (quote (got x ...))]))
        """, 5)


    def test_head_variable_is_refused(self):
        self.assert_refused("""
        (define hd
          (syntax-rules hd []
            [(hd x ...) (quote (hd ...))]))
        """, 4)


    def test_variable_under_too_few_ellipses_is_refused(self):
        self.assert_refused("""
        (define nest
          (syntax-rules nest []
            [(nest (a b) ...) (quote ((b ...) ...))]))
        """, 4)


    def test_syntax_match_value_is_refused(self):
        self.assert_refused("""
        (define sm
          (syntax-match sm
            [(sm (VALUE x)) (quote (got x ...))]))
        """, 4)


    async def test_non_final_ellipsis_variable_splices(self):
        result = await self.define_and_expand("""
        (define mid
          (syntax-rules mid []
            [(mid a ... b) (quote (b a ...))]))
        """, 'mid', "(mid 1 2 3 4)")
        self.assertEqual(cons(4, 1, 2, 3, nil), result)


    async def test_dotted_tail_variable_splices(self):
        result = await self.define_and_expand("""
        (define dot
          (syntax-rules dot []
            [(dot a . rest) (quote (a rest ...))]))
        """, 'dot', "(dot 1 2 3)")
        self.assertEqual(cons(1, 2, 3, nil), result)


    async def test_syntax_match_rest_splices(self):
        result = await self.define_and_expand("""
        (define smr
          (syntax-match smr
            [(smr (REST xs)) (quote (got xs ...))]))
        """, 'smr', "(smr 1 2 3)")
        self.assertEqual(cons(symbol("got"), 1, 2, 3, nil), result)


    async def test_escaped_ellipsis_over_single_form_variable(self):
        result = await self.define_and_expand("""
        (define esc
          (syntax-rules esc []
            [(esc x) (quote (... (x ...)))]))
        """, 'esc', "(esc 1)")
        self.assertEqual(cons(1, Ellipsis, nil), result)


# The end.
