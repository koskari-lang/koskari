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
tests.extras.sphinx.test_builtins_partition

Partition and omit rules for koskari.builtins API documentation
"""

import asyncio
import unittest

import pytest

from koskari.extras.sphinx.partition import (
    _classify_member, binding_stem, collect_builtins_members,
    collect_module_members, partition_members, should_omit_member,
    should_skip_type_documentation)
from koskari.lib import FormalsSpec, nil, pair
from koskari.matcher import CALLEDBY, MATCH, VALUE
from koskari.layout import layout_if
from koskari.module import load_module_source_async, new_module
from koskari.syntax import special
from koskari.types import TypePredicate
from tests import make_callable
from tests.lib.opcode import build_expr


pytestmark = pytest.mark.phase_extras


def _make_syntax():
    pat = MATCH(CALLEDBY(), VALUE('x'))

    @special('partition-test', patterns=pat, unpack='match')
    def handler(compiler, caps):
        """
        Partition test syntax
        """

        return None

    return handler


class TestBuiltinsPartition(unittest.TestCase):

    def test_should_omit_constant_names(self):
        self.assertTrue(should_omit_member('True', True))
        self.assertTrue(should_omit_member('False', False))
        self.assertTrue(should_omit_member('None', None))
        self.assertTrue(should_omit_member('nil', nil))


    def test_should_not_omit_pair_type(self):
        self.assertFalse(should_omit_member('pair', pair))


    def test_should_skip_constant_carrier_types(self):
        self.assertTrue(should_skip_type_documentation(bool))
        self.assertTrue(should_skip_type_documentation(type(None)))
        self.assertTrue(should_skip_type_documentation(type(nil)))


    def test_classify_syntax_compile_reader_types(self):
        syn = _make_syntax()
        self.assertEqual(_classify_member('handler', syn), 'compile')
        self.assertEqual(_classify_member('layout_if', layout_if), 'reader')
        self.assertEqual(_classify_member('pair', pair), 'runtime_types')
        self.assertEqual(
            _classify_member('ValueError', ValueError),
            'runtime_exceptions')


    def test_classify_predicate_and_function(self):
        pred = TypePredicate('pair?', pair)
        self.assertEqual(_classify_member('pair?', pred), 'runtime_callables')

        code, ns = build_expr([
            ['CONST', 1],
            ['RETURN', 1],
        ])
        fn = make_callable(code, ns, FormalsSpec())
        self.assertEqual(_classify_member('fn', fn), 'runtime_callables')


    def test_classify_callable_instance(self):
        """
        A builtin that is an instance called like a function is
        documented among the callables
        """

        members = dict(collect_builtins_members())
        for name in ('help', 'apply', 'koskari-vars'):
            self.assertEqual(
                _classify_member(name, members[name]),
                'runtime_callables')


    def test_binding_stem_splits_prefix_from_name(self):
        self.assertEqual(binding_stem('cond'), ('cond', 'runtime'))
        self.assertEqual(binding_stem('compile/cond'), ('cond', 'compile'))
        self.assertEqual(binding_stem('layout/if'), ('if', 'layout'))
        self.assertEqual(binding_stem('match/foo'), ('foo', 'match'))
        self.assertEqual(binding_stem('fence/bash'), ('bash', 'fence'))


    def test_binding_stem_keeps_slashes_in_the_name(self):
        self.assertEqual(binding_stem('/'), ('/', 'runtime'))
        self.assertEqual(binding_stem('compile//'), ('/', 'compile'))
        self.assertEqual(binding_stem('compile///'), ('//', 'compile'))


    def test_partition_builtins_sections(self):
        sections = partition_members([('pair', pair)])
        titles = [title for title, _stems in sections]
        self.assertEqual(
            titles, ['Forms and functions', 'Types', 'Exceptions'])


    def test_partition_builtins_gathers_facets_under_one_name(self):
        syn = _make_syntax()
        members = [
            ('layout/if', layout_if),
            ('True', True),
            ('compile/if', syn),
            ('if', len),
        ]
        sections = dict(partition_members(members))
        self.assertEqual(
            sections['Forms and functions'],
            [('if', [('runtime', 'if', len),
                     ('compile', 'compile/if', syn),
                     ('layout', 'layout/if', layout_if)])])


    def test_partition_builtins_keeps_distinct_objects_sharing_a_name(self):
        syn = _make_syntax()
        members = [('compile/len', syn), ('len', len)]
        sections = dict(partition_members(members))
        (stem, facets), = sections['Forms and functions']
        self.assertEqual(stem, 'len')
        self.assertEqual(
            [name for _facet, name, _value in facets],
            ['len', 'compile/len'])


    def test_partition_builtins_type_carries_its_other_facets(self):
        syn = _make_syntax()
        members = [('compile/pair', syn), ('pair', pair),
                   ('ValueError', ValueError)]
        sections = dict(partition_members(members))
        self.assertEqual(
            sections['Types'],
            [('pair', [('runtime', 'pair', pair),
                       ('compile', 'compile/pair', syn)])])
        self.assertEqual(
            sections['Exceptions'],
            [('ValueError', [('runtime', 'ValueError', ValueError)])])


    def test_collect_builtins_members_excludes_dunder(self):
        import koskari.builtins as builtins

        names = [name for name, _val in collect_builtins_members(builtins)]
        self.assertNotIn('__name__', names)
        self.assertIn('pair', names)



FORMS_SOURCE = """
(import-from os.path join)
(def greet [name] (str "hello " name))
(def shout [text] (text.upper))
(syntax shout (syntax-rules [] [(shout text) (call shout text)]))
(def unlisted [] None)
"""


def load_forms(source):
    """
    Load s-expression source as a module of its own

    :param source: the module body
    :return: the loaded module
    """

    async def go():
        mod = new_module("sphinx_forms_case", system=True)
        vars(mod)["__file__"] = "<sphinx_forms_case>"
        await load_module_source_async(mod, source, layout=False)
        return mod

    return asyncio.run(go())


class TestCollectModuleMembers(unittest.TestCase):
    """
    What a Koskari module offers for documentation, with and without
    declared exports
    """

    def test_declared_exports_bring_every_facet_of_a_name(self):
        mod = load_forms("(declare-exports greet shout)" + FORMS_SOURCE)
        names = {name for name, _value in collect_module_members(mod)}
        self.assertEqual(names, {"greet", "shout", "compile/shout"})


    def test_without_exports_own_definitions_are_documented(self):
        mod = load_forms(FORMS_SOURCE)
        names = {name for name, _value in collect_module_members(mod)}
        self.assertLessEqual(
            {"greet", "shout", "compile/shout", "unlisted"}, names)


    def test_without_exports_an_imported_function_is_left_out(self):
        mod = load_forms(FORMS_SOURCE)
        names = {name for name, _value in collect_module_members(mod)}
        self.assertNotIn("join", names)


    def test_members_group_into_facets_of_a_name(self):
        mod = load_forms("(declare-exports greet shout)" + FORMS_SOURCE)
        sections = dict(partition_members(collect_module_members(mod)))
        stems = dict(sections["Forms and functions"])
        self.assertEqual(
            [name for _facet, name, _value in stems["shout"]],
            ["shout", "compile/shout"])
        self.assertEqual(
            [name for _facet, name, _value in stems["greet"]], ["greet"])


# The end.
