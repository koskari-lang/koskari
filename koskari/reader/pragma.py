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
koskari.reader.pragma

Reader-side pragma settings, registered into the koskari.pragma registry at
import: reader/brackets, reader/index-brackets, reader/dot-attrs,
reader/string-segments, reader/unary, reader/fences. The settings the
layout reader consumes are in koskari.layout.pragma. Each setting's
``default`` is its baseline (value when undeclared); the function's argument
defaults are the parameter defaults (value when declared but the arg is
omitted).

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


from ..pragma import pragma_setting


@pragma_setting("reader/brackets", True)
def reader_brackets(enabled: bool = True) -> bool:
    """
    Whether ``[ ]`` reads into distinct bracket-pair / bracket-nil values
    (baseline on) rather than plain pairs
    """

    return enabled


@pragma_setting("reader/index-brackets", True)
def reader_index_brackets(enabled: bool = True) -> bool:
    """
    Whether an ``[ ... ]`` group attached directly to a value desugars
    into ``(item VALUE KEY)``
    """

    return enabled


@pragma_setting("reader/dot-attrs", True)
def reader_dot_attrs(enabled: bool = True) -> bool:
    """
    Whether ``.`` reads as attribute access (baseline on), both within an
    atom (``foo.bar``) and attached to any just-read value
    (``(get-fn x).baz``)
    """

    return enabled


@pragma_setting("reader/string-segments", True)
def reader_string_segments(enabled: bool = True) -> bool:
    """
    Whether a ``-`` attached to a string literal's closing quote continues
    it into the next quoted segment (baseline on), joining into
    ``compile/#str``
    """

    return enabled


@pragma_setting("reader/unary", True)
def reader_unary(enabled: bool = True) -> bool:
    """
    Whether ``-``, ``+``, and ``~`` attached to the front of a name, a
    digit, or a delimited form read as the unary call ``(OP FORM)``
    (baseline on), so ``-x`` is ``(- x)``, ``+x`` is ``(+ x)``, and
    ``~(f y)`` is ``(~ (f y))``. A signed number keeps its sign as part
    of the literal, and an operator followed by anything else stays an
    ordinary atom
    """

    return enabled


@pragma_setting("reader/fences", True)
def reader_fences(enabled: bool = True) -> bool:
    """
    Whether triple-backtick fences read into compile/apply-fence forms
    (baseline on); off, backtick keeps only its quasiquote readings
    """

    return enabled


# The end.
