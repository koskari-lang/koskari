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
koskari.layout

Layout, the indentation-based block syntax: the reader that turns
indented source into block forms, the handlers that lower each kind of
block, and the application of those handlers to block forms.

Importing this package registers every handler into the builtins and
the layout reader's pragma settings into the pragma registry.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


from . import pragma as _pragma  # noqa: F401
from .handlers import (
    Layout, apply_layout, apply_layouts, apply_lines, find_layout, is_block,
    is_line, layout, reader_for)
from .handlers.basics import (
    layout_block, layout_block_begin, layout_global,
    layout_inline_block, layout_quasiquote, layout_quasiquote_syntax,
    layout_quote, layout_quote_syntax)
from .handlers.classes import layout_build_class, layout_class
from .handlers.conditionals import layout_if, layout_match, layout_switch
from .handlers.define_syntax import (
    layout_bare_syntax, layout_macro_match, layout_macro_rules,
    layout_special_match, layout_special_rules, layout_syntax_match,
    layout_syntax_rules)
from .handlers.dyn_wind import layout_dyn_wind
from .handlers.exceptions import layout_try
from .handlers.loops import layout_for_each, layout_while
from .pragma import IndentMismatch
from .reader import (
    BLOCK, BLOCKS, COLON, LINE, LINE_END, IndentAwareStream, LayoutReader)


__all__ = (
    "Layout",
    "layout",

    "LayoutReader",
    "IndentAwareStream",
    "IndentMismatch",

    "BLOCK",
    "BLOCKS",
    "COLON",
    "LINE",
    "LINE_END",

    "layout_block",
    "layout_block_begin",
    "layout_global",
    "layout_inline_block",

    "layout_bare_syntax",
    "layout_quote",
    "layout_quasiquote",
    "layout_quote_syntax",
    "layout_quasiquote_syntax",
    "layout_build_class",
    "layout_class",
    "layout_dyn_wind",
    "layout_if",
    "layout_match",
    "layout_macro_match",
    "layout_macro_rules",
    "layout_special_match",
    "layout_special_rules",
    "layout_syntax_match",
    "layout_syntax_rules",
    "layout_switch",
    "layout_try",
    "layout_while",
    "layout_for_each",

    "apply_layout",
    "apply_layouts",
    "apply_lines",
    "find_layout",
    "is_block",
    "is_line",
    "reader_for",
)


# The end.
