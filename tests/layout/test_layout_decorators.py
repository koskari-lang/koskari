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
tests.layout.test_layout_decorators

Layout _layout_macros @ prefix producing decorate forms.
"""

from textwrap import dedent
from unittest import IsolatedAsyncioTestCase

import pytest

import koskari.compile.specials as _koskari_compile_specials  # noqa: F401
import koskari.layout as _koskari_layout  # noqa: F401
from koskari.bootstrap import _BUILTIN_REGISTRY
from koskari.compile.helpers import pycons
from koskari.exceptions import ReaderEOF, ReaderSyntaxError
from koskari.lib import keyword, symbol
from koskari.layout import IndentAwareStream, LayoutReader
from koskari.reader import source_str

from . import parse_layout


pytestmark = pytest.mark.phase_infra


class TestLayoutDecorateBlock(IsolatedAsyncioTestCase):

    async def test_single_decorator_class(self):
        src = """
        @foo
        class Obj []:
          x
        """

        inner = pycons(
            (symbol('class'),
             symbol('Obj'),
             (),
             (symbol('begin'), symbol('x'))))

        expected = pycons(
            (symbol('decorate'),
             (symbol('foo'),),
             inner))

        result = parse_layout(src)
        self.assertEqual(result, expected)


    async def test_two_decorators_implicit_call(self):
        src = """
        @foo
        @bar 123
        class Obj []:
          x
        """

        inner = pycons(
            (symbol('class'),
             symbol('Obj'),
             (),
             (symbol('begin'), symbol('x'))))

        expected = pycons(
            (symbol('decorate'),
             (symbol('foo'), (symbol('bar'), 123)),
             inner))

        result = parse_layout(src)
        self.assertEqual(result, expected)


    async def test_decorator_explicit_sexpr_call(self):
        # @(…) must use the layout @ path, not matmul (@ as first token on line).
        src = """
        @(foo 123)
        class Obj []:
          x
        """

        inner = pycons(
            (symbol('class'),
             symbol('Obj'),
             (),
             (symbol('begin'), symbol('x'))))

        expected = pycons(
            (symbol('decorate'),
             ((symbol('foo'), 123),),
             inner))

        result = parse_layout(src)
        self.assertEqual(result, expected)


    async def test_decorated_sexpr_inner(self):
        src = """
        @foo
        (list 1)
        """

        inner = pycons((symbol('list'), 1))

        expected = pycons(
            (symbol('decorate'),
             (symbol('foo'),),
             inner))

        result = parse_layout(src)
        self.assertEqual(result, expected)


    async def test_decorated_if_with_else_peer(self):
        src = """
        @mark
        if cond:
          a
        else:
          b
        """

        inner = pycons(
            (symbol('cond'),
             (symbol('cond'), symbol('a')),
             (keyword('else'), symbol('b'))))

        expected = pycons(
            (symbol('decorate'),
             (symbol('mark'),),
             inner))

        result = parse_layout(src)
        self.assertEqual(result, expected)


class TestLayoutDecorateErrors(IsolatedAsyncioTestCase):

    async def test_empty_decorator_line_errors(self):
        src = """
        @
        class Obj []:
          x
        """

        builtins = dict(_BUILTIN_REGISTRY)
        reader = LayoutReader(builtins)
        reader.set_layout_modes(layout_decorators=True)
        stream = IndentAwareStream.from_source(source_str(src, '<unittest>'))

        with self.assertRaises(ReaderSyntaxError) as ctx:
            reader.read(stream)

        self.assertIn('empty decorator line', str(ctx.exception).lower())


class TestLayoutDecorateLayoutMacroDisabled(IsolatedAsyncioTestCase):

    async def test_without_at_layout_macro_atom_fallback(self):
        """
        Subclass omits @ from _layout_macros; @foo reads as a symbol-headed line
        """

        class LayoutReaderNoAt(LayoutReader):

            def _add_default_macros(self):
                super()._add_default_macros()
                del self._layout_macros['@']

        builtins = dict(_BUILTIN_REGISTRY)

        reader = LayoutReaderNoAt(builtins)
        stream = IndentAwareStream.from_source(
            source_str('@foo\nclass Obj []:\n  x\n', '<unittest>'))
        result = reader.read(stream)

        self.assertTrue(str(result).startswith('@'))


class TestDecoratorPragmaGate(IsolatedAsyncioTestCase):
    """
    The @ layout macro is gated by the reader/decorators pragma: off on a
    raw reader, on at the pragma baseline, and declarable off per module.
    """

    SRC = '@foo\nclass Obj []:\n  x\n'


    async def test_bare_reader_reads_at_as_atom(self):
        """
        A directly-constructed reader has no decorator surface; a leading
        @ line reads through the ordinary atom path
        """

        reader = LayoutReader(dict(_BUILTIN_REGISTRY))
        stream = IndentAwareStream.from_source(
            source_str(self.SRC, '<unittest>'))
        result = reader.read(stream)

        self.assertTrue(str(result).startswith('@'))


    async def test_pragma_baseline_enables_decorators(self):
        """
        A reader built from a default pragma lowers @ lines to
        decorate
        """

        reader = LayoutReader.from_pragma(dict(_BUILTIN_REGISTRY))
        stream = IndentAwareStream.from_source(
            source_str(self.SRC, '<unittest>'))
        result = reader.read(stream)

        head, _rest = result
        self.assertEqual(head, symbol('decorate'))


    async def test_pragma_declared_off_disables_decorators(self):
        """
        reader/decorators False in the pragma turns the surface off
        """

        from koskari.pragma import ModulePragma

        pragma = ModulePragma({"reader/decorators": False})
        reader = LayoutReader.from_pragma(
            dict(_BUILTIN_REGISTRY), pragma=pragma)
        stream = IndentAwareStream.from_source(
            source_str(self.SRC, '<unittest>'))
        result = reader.read(stream)

        self.assertTrue(str(result).startswith('@'))


class TestLayoutDecorateKeywords(IsolatedAsyncioTestCase):
    """
    A decorator line reads its forms as any other layout line does, so
    name: is a keyword argument with or without the parentheses
    """

    # each bare decorator source beside its parenthesised spelling
    PAIRS = (
        ("""
         @beer size: 2
         def tacos [x]:
           x
         """,
         """
         @(beer size: 2)
         def tacos [x]:
           x
         """),
        ("""
         @pizza beer size: 2 *: toppings **: extras
         def tacos [x]:
           x
         """,
         """
         @(pizza beer size: 2 *: toppings **: extras)
         def tacos [x]:
           x
         """),
        ("""
         @pizza
         @beer size: 2
         @tacos
         def lunch [x]:
           x
         """,
         """
         @pizza
         @(beer size: 2)
         @tacos
         def lunch [x]:
           x
         """),
        ("""
         @beer size: 2
         class Tacos []:
           x
         """,
         """
         @(beer size: 2)
         class Tacos []:
           x
         """),
        ("""
         @beer size: 2
         define tacos 1
         """,
         """
         @(beer size: 2)
         define tacos 1
         """),
        ("""
         @beer size: 2
         async def tacos [x]:
           x
         """,
         """
         @(beer size: 2)
         async def tacos [x]:
           x
         """),
        ("""
         class Lunch []:
           @beer size: 2
           def tacos [self]:
             self
         """,
         """
         class Lunch []:
           @(beer size: 2)
           def tacos [self]:
             self
         """),
    )


    async def test_keyword_argument_is_a_keyword(self):
        src = """
        @beer size: 2
        def tacos [x]:
          x
        """

        expected = pycons((symbol('beer'), keyword('size'), 2))

        decorators = parse_layout(src).cdr.car
        self.assertEqual(decorators.car, expected)


    async def test_bare_line_reads_as_parenthesised(self):
        for bare, parenthesised in self.PAIRS:
            with self.subTest(src=dedent(bare)):
                self.assertEqual(
                    parse_layout(bare), parse_layout(parenthesised))


    async def test_positional_arguments_read_as_parenthesised(self):
        # control: no colon on the line
        bare = """
        @beer 2 "pizza" [tacos]
        def lunch [x]:
          x
        """
        parenthesised = """
        @(beer 2 "pizza" [tacos])
        def lunch [x]:
          x
        """
        self.assertEqual(parse_layout(bare), parse_layout(parenthesised))


    async def test_parenthesised_keyword_argument(self):
        # control: the parenthesised spelling holds a keyword
        src = """
        @(beer size: 2)
        def tacos [x]:
          x
        """
        decorators = parse_layout(src).cdr.car
        self.assertIs(decorators.car.cdr.car, keyword('size'))


    async def test_leading_colon_keyword_argument(self):
        # control: :size is a keyword on a decorator line already
        src = """
        @beer :size 2
        def tacos [x]:
          x
        """
        decorators = parse_layout(src).cdr.car
        self.assertIs(decorators.car.cdr.car, keyword('size'))


class TestLayoutDecorateComments(IsolatedAsyncioTestCase):
    """
    A comment after the forms of a decorator line is no part of the
    line
    """

    async def test_trailing_comment_on_bare_name(self):
        commented = """
        @beer ; cold
        def tacos [x]:
          x
        """
        plain = """
        @beer
        def tacos [x]:
          x
        """
        self.assertEqual(parse_layout(commented), parse_layout(plain))


    async def test_trailing_comment_after_keyword_argument(self):
        commented = """
        @pizza ; hot
        @beer size: 2 ; cold
        def tacos [x]:
          x
        """
        plain = """
        @pizza
        @(beer size: 2)
        def tacos [x]:
          x
        """
        self.assertEqual(parse_layout(commented), parse_layout(plain))


    async def test_trailing_comment_in_class_body(self):
        # control: a body line's comment is skipped already
        commented = """
        class Lunch []:
          @beer ; cold
          def tacos [self]:
            self
        """
        plain = """
        class Lunch []:
          @beer
          def tacos [self]:
            self
        """
        self.assertEqual(parse_layout(commented), parse_layout(plain))


class TestLayoutDecorateForms(IsolatedAsyncioTestCase):
    """
    A decorator is one layout form, a line or a block, read as any other
    is: a block decorator reads as the line it would fold to
    """

    # each block decorator source beside its one-line spelling
    PAIRS = (
        ("""
         @beer pizza:
             size: 2
         def tacos [x]:
           x
         """,
         """
         @beer pizza size: 2
         def tacos [x]:
           x
         """),
        ("""
         @beer:
           size: 2
           pizza
         def tacos [x]:
           x
         """,
         """
         @beer size: 2 pizza
         def tacos [x]:
           x
         """),
        ("""
         @beer:
           pizza tacos
           (pizza tacos)
           size: + 1 2
         def lunch [x]:
           x
         """,
         """
         @beer (pizza tacos) (pizza tacos) size: (+ 1 2)
         def lunch [x]:
           x
         """),
        ("""
         @beer:
           pizza hot:
             size: 2
         def tacos [x]:
           x
         """,
         """
         @beer (pizza hot size: 2)
         def tacos [x]:
           x
         """),
        ("""
         @beer:
           size: 2
         @tacos
         def lunch [x]:
           x
         """,
         """
         @beer size: 2
         @tacos
         def lunch [x]:
           x
         """),
        ("""
         @pizza:
           hot: 1
         @beer:
           size: 2
         def tacos [x]:
           x
         """,
         """
         @pizza hot: 1
         @beer size: 2
         def tacos [x]:
           x
         """),
        ("""
         @pizza
         @beer:
           size: 2
         @tacos 3
         def lunch [x]:
           x
         """,
         """
         @pizza
         @beer size: 2
         @tacos 3
         def lunch [x]:
           x
         """),
        ("""
         @beer: ; cold
           size: 2 ; small

           ; and nothing more
         def tacos [x]:
           x
         """,
         """
         @beer size: 2
         def tacos [x]:
           x
         """),
        ("""
         @beer:
           size: 2
         class Tacos []:
           x
         """,
         """
         @beer size: 2
         class Tacos []:
           x
         """),
        ("""
         @beer:
           size: 2
         define tacos 1
         """,
         """
         @beer size: 2
         define tacos 1
         """),
        ("""
         @beer:
           size: 2
         if pizza:
           tacos
         else:
           beer
         """,
         """
         @beer size: 2
         if pizza:
           tacos
         else:
           beer
         """),
        ("""
         class Lunch []:
           @beer:
             size: 2
           @staticmethod
           def tacos [x]:
             x
           def pizza [self]:
             self
         """,
         """
         class Lunch []:
           @beer size: 2
           @staticmethod
           def tacos [x]:
             x
           def pizza [self]:
             self
         """),
        ("""
         @let [[beer 0]]:
         def tacos [x]:
           x
         """,
         """
         @let [[beer 0]]
         def tacos [x]:
           x
         """),
        ("""
         @let [[beer 0]]:
           beer
         def tacos [x]:
           x
         """,
         """
         @(let [[beer 0]] beer)
         def tacos [x]:
           x
         """),
        ("""
         @if pizza:
           beer
          else:
           tacos
         def lunch [x]:
           x
         """,
         """
         @(cond (pizza beer) (else: tacos))
         def lunch [x]:
           x
         """),
    )


    async def test_block_decorator(self):
        src = """
        @beer:
          size: 2
        def tacos [x]:
          x
        """

        expected = pycons((symbol('beer'), keyword('size'), 2))

        decorators = parse_layout(src).cdr.car
        self.assertEqual(decorators.car, expected)
        self.assertFalse(decorators.cdr)


    async def test_block_reads_as_line(self):
        for block, line in self.PAIRS:
            with self.subTest(src=dedent(block)):
                self.assertEqual(parse_layout(block), parse_layout(line))


    async def test_block_without_body_is_a_call(self):
        # a header with nothing under it is the call of its head, as it
        # is on any other line
        pairs = (
            ("@beer:\ndef tacos [x]:\n  x\n",
             "@(beer)\ndef tacos [x]:\n  x\n"),
            ("@beer size:\ndef tacos [x]:\n  x\n",
             "@beer size\ndef tacos [x]:\n  x\n"),
            ("@beer size: 2 :\ndef tacos [x]:\n  x\n",
             "@beer size: 2\ndef tacos [x]:\n  x\n"),
        )
        for block, line in pairs:
            with self.subTest(src=block):
                self.assertEqual(parse_layout(block), parse_layout(line))


    async def test_comment_line_between_decorators(self):
        # the decorators either side of a comment line are one list
        commented = """
        @pizza
        ; cold
          ; colder
        @beer
        def tacos [x]:
          x
        """
        plain = """
        @pizza
        @beer
        def tacos [x]:
          x
        """
        self.assertEqual(parse_layout(commented), parse_layout(plain))


    async def test_subject_must_align_after_block(self):
        sources = (
            "@beer:\n  size: 2\n def tacos [x]:\n   x\n",
            "@beer:\n size: 2\ndef tacos [x]:\n  x\n",
            "class Lunch []:\n  @beer:\n    size: 2\npizza\n",
        )
        for src in sources:
            with self.subTest(src=src):
                with self.assertRaises(ReaderSyntaxError) as caught:
                    parse_layout(src)
                self.assertIn('must align', str(caught.exception))


    async def test_end_of_source_after_block(self):
        sources = (
            "@beer:\n  size: 2\n",
            "@beer:\n  size: 2\n  def tacos [x]:\n    x\n",
        )
        for src in sources:
            with self.subTest(src=src):
                with self.assertRaises(ReaderEOF):
                    parse_layout(src)


    async def test_bare_name_stays_a_name(self):
        # control: one form on the line is that form, not a call of it
        src = """
        @beer
        def tacos [x]:
          x
        """
        decorators = parse_layout(src).cdr.car
        self.assertIs(decorators.car, symbol('beer'))


    async def test_empty_line_is_not_the_next_line(self):
        # control: nothing after the @ is an error, with or without a
        # comment; the form on the next line is not taken for it
        sources = (
            "@\nbeer\ndef tacos [x]:\n  x\n",
            "@ ; cold\nbeer\ndef tacos [x]:\n  x\n",
        )
        for src in sources:
            with self.subTest(src=src):
                with self.assertRaises(ReaderSyntaxError) as caught:
                    parse_layout(src)
                self.assertIn('empty decorator line', str(caught.exception))


    async def test_spliced_decorator_in_quasiquoted_block(self):
        # control: a decorator that is only ,@FORM stays a splice form
        src = """
        `block:
          @,@pizza
          def tacos [x]:
            x
        """
        self.assertIn(
            "(decorate ((unquote-splicing pizza))", str(parse_layout(src)))


# The end.
