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
Tests for kos_help and Syntax help integration

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import re
import unittest
from unittest import mock

import pytest

from koskari.matcher import CALLEDBY, MATCH, VALUE
from koskari.layout import layout_if
from koskari.syntax import special


pytestmark = pytest.mark.phase_basics

kos_help_text = None


def setUpModule():
    """
    Import koskari.help at execution time, not collection

    koskari.help is written in Koskari; loading it needs the import
    hook and the full bootstrap, which earlier phases should not pull
    in during collection.
    """

    global kos_help_text

    from koskari.importer import install
    install()

    from koskari.help import kos_help_text


def _plain_help(text):
    return re.sub(r'.\x08', '', text)


def _make_foo_syntax():
    """
    Build a Syntax via @special with a known docstring
    """

    pat = MATCH(CALLEDBY(), VALUE('x'))

    @special('foo', patterns=pat, unpack='match')
    def handler(compiler, caps):
        """
        Doc line for compile/foo
        """

        return None

    return handler


class TestHelpBinding(unittest.TestCase):
    """
    The help builtin shown as a value, as a session shows it when help
    is entered without a call
    """


    def test_kos_repr_says_how_to_call_help(self):
        from koskari.builtins import help as kos_help_binding
        from koskari.lib import kos_repr

        text = kos_repr(kos_help_binding)
        self.assertIn('(help name)', text)
        self.assertNotIn(' at 0x', text)


class TestHelpCall(unittest.IsolatedAsyncioTestCase):
    """
    The help builtin called as a function. The call runs a plain Koskari
    definition, so Python callers have to await it.
    """


    async def test_call_without_namespace_looks_in_the_builtins(self):
        from koskari.builtins import help as kos_help_binding

        with mock.patch('pydoc.pager') as pager:
            await kos_help_binding('print')

        text = _plain_help(pager.call_args[0][0])
        self.assertIn('print(*args', text)


class TestKosHelp(unittest.IsolatedAsyncioTestCase):
    """
    kos_help_text is a plain Koskari definition, so Python callers have
    to await it.
    """


    async def test_kos_help_finds_compile_prefixed_binding(self):
        syn = _make_foo_syntax()
        ns = {'compile/foo': syn}
        text = _plain_help(await kos_help_text('foo', ns))
        self.assertIn('compile/foo', text)
        self.assertIn('Doc line for compile/foo', text)


    async def test_kos_help_finds_fence_prefixed_binding(self):
        from koskari.fences import Fence

        ns = {'fence/json': Fence('json', lambda raw, meta: raw)}
        text = _plain_help(await kos_help_text('json', ns))
        self.assertIn('fence/json', text)


    async def test_kos_help_uses_syntax_help(self):
        syn = _make_foo_syntax()
        ns = {'compile/foo': syn}
        text = _plain_help(await kos_help_text('foo', ns))
        self.assertIn('Accepts', text)
        self.assertIn('compile/foo', text)
        self.assertIn('VALUE', text)


    async def test_kos_help_pydoc_fallback_for_python_binding(self):
        def py_fn():
            """
            Python fallback doc line
            """
            pass

        ns = {'my-fn': py_fn}
        text = _plain_help(await kos_help_text('my-fn', ns))
        self.assertIn('my-fn', text)
        self.assertIn('Python fallback doc line', text)
        self.assertIn('py_fn', text)


    async def test_special_steals_doc(self):
        syn = _make_foo_syntax()
        self.assertIn('Doc line for compile/foo', syn.__doc__)


    async def test_kos_help_uses_layout_handler_help(self):
        ns = {'layout/if': layout_if}
        text = _plain_help(await kos_help_text('if', ns))
        self.assertIn('layout/if', text)
        self.assertIn('Lower if/elif/else block sources', text)
        self.assertIn('Peers', text)
        self.assertIn('elif', text)
        self.assertIn('else', text)


    async def test_layout_steals_doc(self):
        self.assertIn('Lower if/elif/else block sources', layout_if.__doc__)


    async def test_kos_help_error_inside_handler_propagates_as_itself(self):
        class Broken:
            def __kos_help__(self, formatter):
                raise TypeError("boom from inside the handler")

        with self.assertRaises(TypeError) as caught:
            await kos_help_text('broken', {'broken': Broken()})
        self.assertEqual(str(caught.exception), "boom from inside the handler")


    async def test_kos_help_legacy_help_returns_text(self):
        class Legacy:
            def __help__(self):
                return "legacy text"

        text = _plain_help(await kos_help_text('legacy', {'legacy': Legacy()}))
        self.assertIn('legacy text', text)


    async def test_kos_help_of_class_is_not_its_instances_help(self):
        class Tacos:
            """
            Tacos doc line
            """

            def __kos_help__(self, formatter):
                formatter.paragraph("tacos help")

        class Beer:
            """
            Beer doc line
            """

            def __help__(self):
                return "beer help"

        text = _plain_help(await kos_help_text('tacos', {'tacos': Tacos()}))
        self.assertIn('tacos help', text)
        text = _plain_help(await kos_help_text('beer', {'beer': Beer()}))
        self.assertIn('beer help', text)

        text = _plain_help(await kos_help_text('tacos', {'tacos': Tacos}))
        self.assertIn('Tacos doc line', text)
        self.assertNotIn('tacos help', text)
        text = _plain_help(await kos_help_text('beer', {'beer': Beer}))
        self.assertIn('Beer doc line', text)
        self.assertNotIn('beer help', text)


# The end.
