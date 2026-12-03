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
Tests for the print builtin: what it writes for each kind of argument,
its keyword arguments, and its calls into the file it is given

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import contextlib
import io
import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_basics


class FlushCounter(io.StringIO):
    """
    A text file that counts the flushes asked of it
    """

    flushes = 0

    def flush(self):
        self.flushes += 1
        super().flush()


def run_source(source, **bindings):
    """
    Load source as a module with out bound to a fresh text file, and
    return that file

    :param source: s-expression source for the module body
    :param bindings: further names to bind in the module before it loads
    :return: the file bound as out
    """

    out = bindings.pop("out", None) or io.StringIO()

    async def go():
        mod = new_module("print_case", system=True)
        ns = vars(mod)
        ns["__file__"] = "<print_case>"
        ns["out"] = out
        for name, val in bindings.items():
            ns[name] = val
        await load_module_source_async(mod, source, layout=False)

    asyncio.run(go())
    return out


class TestPrintConversion(unittest.TestCase):
    """
    An argument is written through its own __str__ when its type has
    one, and as repr shows it otherwise
    """

    def test_string_is_written_bare(self):
        out = run_source('(print "foo" file: out)')
        self.assertEqual(out.getvalue(), "foo\n")

    def test_list_elements_are_in_koskari_form(self):
        out = run_source("""(print #["a" 'b] file: out)""")
        self.assertEqual(out.getvalue(), '#["a" b]\n')

    def test_dict_elements_are_in_koskari_form(self):
        out = run_source('(print (dict k: (quote v)) file: out)')
        self.assertEqual(out.getvalue(), '#{"k": v}\n')

    def test_exception_writes_its_message(self):
        out = run_source('(print (ValueError "boom") file: out)')
        self.assertEqual(out.getvalue(), "boom\n")

    def test_bytes_are_written_as_python_does(self):
        out = run_source('(print b"x" file: out)')
        self.assertEqual(out.getvalue(), "b'x'\n")

    def test_symbol_and_number(self):
        out = run_source('(print (quote sym) 3 None file: out)')
        self.assertEqual(out.getvalue(), "sym 3 None\n")


class TestPrintKeywords(unittest.TestCase):
    """
    sep, end, file and flush behave as they do for Python's print
    """

    def test_no_arguments_writes_end(self):
        out = run_source('(print file: out)')
        self.assertEqual(out.getvalue(), "\n")

    def test_sep_and_end(self):
        out = run_source('(print "a" "b" sep: "-" end: "!" file: out)')
        self.assertEqual(out.getvalue(), "a-b!")

    def test_none_sep_and_end_take_the_defaults(self):
        out = run_source('(print "a" "b" sep: None end: None file: out)')
        self.assertEqual(out.getvalue(), "a b\n")

    def test_sep_must_be_a_string(self):
        with self.assertRaises(TypeError):
            run_source('(print "a" sep: 3 file: out)')

    def test_end_must_be_a_string(self):
        with self.assertRaises(TypeError):
            run_source('(print "a" end: 3 file: out)')

    def test_file_defaults_to_stdout_at_call_time(self):
        held = io.StringIO()
        with contextlib.redirect_stdout(held):
            run_source('(print "to stdout")')
        self.assertEqual(held.getvalue(), "to stdout\n")

    def test_flush(self):
        out = run_source(
            '(print "a" file: out flush: True)', out=FlushCounter())
        self.assertEqual(out.flushes, 1)

    def test_no_flush_by_default(self):
        out = run_source('(print "a" file: out)', out=FlushCounter())
        self.assertEqual(out.flushes, 0)


class TestPrintIsADemand(unittest.TestCase):
    """
    print completes within its call, so Python code can call it or take
    it as a callback, and it never suspends
    """

    KOSKARI_FILE = """
    (class Upper []
      (def write [self text]
        (out.write (text.upper))))
    (print "a" "b" file: (Upper))
    """

    WAITING_FILE = """
    (import asyncio)
    (class Waiting []
      (def write [self text]
        (asyncio.sleep 0)
        (out.write text)))
    (print "a" file: (Waiting))
    """

    def test_called_from_python(self):
        from koskari.builtins import print as kos_print

        out = io.StringIO()
        self.assertIsNone(kos_print("a", ["b"], file=out))
        self.assertEqual(out.getvalue(), 'a #["b"]\n')

    def test_as_a_python_callback(self):
        held = io.StringIO()
        with contextlib.redirect_stdout(held):
            run_source('(list (py-map print #["m1" "m2"]))')
        self.assertEqual(held.getvalue(), "m1\nm2\n")

    def test_file_with_a_koskari_write(self):
        out = run_source(self.KOSKARI_FILE)
        self.assertEqual(out.getvalue(), "A B\n")

    def test_file_whose_write_waits_is_refused(self):
        from koskari.lib import KoskariSyncViolation

        with self.assertRaises(KoskariSyncViolation):
            run_source(self.WAITING_FILE)


# The end.
