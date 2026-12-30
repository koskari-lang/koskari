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
tests.importer.test_lazy_import

The lazy prefix over import and import-from: the names are bound at
once, and the import runs at the first read of one of them.
Runs at phase_basics because lazy is a macro from bootstrap.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import importlib
import os
import shutil
import sys
import tempfile
import types
import unittest
from textwrap import dedent

import pytest

from koskari.compile import Compiler
from koskari.exceptions import SyntaxMatchError
from koskari.lib import Module, ModuleNamespace, demand_call
from koskari.reader import default_reader, source_str


pytestmark = pytest.mark.phase_basics


class Finder:
    """
    A meta path finder serving a fixed set of empty modules, counting
    how often each is loaded
    """

    def __init__(self, contents):
        self.contents = contents
        self.loads = []


    def find_spec(self, name, path, target=None):
        if name not in self.contents:
            return None
        from importlib.machinery import ModuleSpec
        is_package = any(
            other.startswith(f"{name}.") for other in self.contents)
        return ModuleSpec(name, self, is_package=is_package)


    def create_module(self, spec):
        return types.ModuleType(spec.name)


    def exec_module(self, module):
        self.loads.append(module.__name__)
        vars(module).update(self.contents[module.__name__])


class TestLazyImport(unittest.IsolatedAsyncioTestCase):


    def setUp(self):
        self.finder = Finder({
            "lazy_one": {"alpha": 1, "beta": 2},
            "lazy_pkg": {},
            "lazy_pkg.inner": {"gamma": 3},
        })
        sys.meta_path.insert(0, self.finder)
        self.addCleanup(self.forget)


    def forget(self):
        sys.meta_path.remove(self.finder)
        for name in self.finder.contents:
            sys.modules.pop(name, None)


    def module(self):
        import koskari.builtins as builtins

        bltns = dict(vars(builtins))
        bltns["finder"] = self.finder
        mod_ns = ModuleNamespace("test", bltns)
        return mod_ns, Module(mod_ns)


    async def evaluate(self, src_str, module=None):
        if module is None:
            module = self.module()
        mod_ns, module = module
        source = default_reader.read(source_str(src_str, __file__))
        compiler = Compiler("<unittest>", module, filename=__file__)
        fragment = compiler.compile_expression(source)
        return await fragment.as_expression(mod_ns)()


    async def test_import_waits_for_the_first_read(self):
        result = await self.evaluate("""
        (let []
          (lazy import lazy_one)
          (var before (list finder.loads))
          (var value lazy_one.alpha)
          #(before value (list finder.loads)))
        """)
        self.assertEqual(result, ([], 1, ["lazy_one"]))


    async def test_import_runs_once(self):
        result = await self.evaluate("""
        (let []
          (lazy import lazy_one)
          #(lazy_one.alpha lazy_one.beta))
        """)
        self.assertEqual(result, (1, 2))
        self.assertEqual(self.finder.loads, ["lazy_one"])


    async def test_unread_name_never_imports(self):
        result = await self.evaluate("""
        (let []
          (lazy import lazy_one)
          5)
        """)
        self.assertEqual(result, 5)
        self.assertEqual(self.finder.loads, [])


    async def test_dotted_name_binds_the_root(self):
        result = await self.evaluate("""
        (let []
          (lazy import lazy_pkg.inner)
          lazy_pkg.inner.gamma)
        """)
        self.assertEqual(result, 3)


    async def test_member_form_binds_the_as_name(self):
        result = await self.evaluate("""
        (let []
          (lazy import [lazy_pkg.inner as: inner])
          inner.gamma)
        """)
        self.assertEqual(result, 3)


    async def test_import_from(self):
        result = await self.evaluate("""
        (let []
          (lazy import-from lazy_one alpha [beta as: b])
          #(alpha b))
        """)
        self.assertEqual(result, (1, 2))
        self.assertEqual(self.finder.loads, ["lazy_one"])


    async def test_import_from_unread_never_imports(self):
        await self.evaluate("""
        (let []
          (lazy import-from lazy_one alpha beta)
          None)
        """)
        self.assertEqual(self.finder.loads, [])


    async def test_failure_raises_at_the_read(self):
        with self.assertRaises(ImportError):
            await self.evaluate("""
            (let []
              (lazy import lazy_missing)
              lazy_missing)
            """)


    async def test_read_after_a_failure_imports_again(self):
        module = self.module()
        await self.evaluate("(lazy import lazy_late)", module)
        with self.assertRaises(ImportError):
            await self.evaluate("lazy_late", module)

        self.finder.contents["lazy_late"] = {"delta": 4}
        result = await self.evaluate("lazy_late.delta", module)
        self.assertEqual(result, 4)


    async def test_store_is_refused(self):
        with self.assertRaises(ValueError):
            await self.evaluate("""
            (let []
              (lazy import lazy_one)
              (set! lazy_one 5))
            """)
        self.assertEqual(self.finder.loads, [])


    async def test_other_forms_are_refused(self):
        with self.assertRaises(SyntaxMatchError):
            await self.evaluate("(lazy import-all-from lazy_one)")



class TestRelativeLazyImportFromATemplate(unittest.TestCase):
    """
    A template that writes a relative lazy import binds the leaf its
    own references read
    """

    MACROS = """
    (define-syntax one-lazy
      (syntax-rules []
        [(one-lazy name)
         (begin (lazy import .lazy_util) (def name [] lazy_util.value))]))

    (define-syntax two-lazy
      (syntax-rules []
        [(two-lazy name)
         (begin
           (lazy import .lazy_util)
           (lazy import .lazy_util)
           (def name [] lazy_util.value))]))
    """


    def setUp(self):
        self.tmpdir = tempfile.mkdtemp(prefix="koskari_lazy_")
        self.addCleanup(shutil.rmtree, self.tmpdir, True)
        self.pkg = os.path.join(self.tmpdir, "lazy_rel")
        os.mkdir(self.pkg)
        self.write("__init__", "")
        self.write("lazy_util", "(var value 7)")
        self.write("macros", self.MACROS)
        sys.path.insert(0, self.tmpdir)
        self.addCleanup(self.forget)


    def forget(self):
        sys.path.remove(self.tmpdir)
        for name in tuple(sys.modules):
            if name == "lazy_rel" or name.startswith("lazy_rel."):
                del sys.modules[name]


    def write(self, name, src):
        path = os.path.join(self.pkg, name + ".ki")
        with open(path, "w", encoding="utf-8") as out:
            out.write(dedent(src))
        importlib.invalidate_caches()


    def test_template_reads_the_leaf_it_imported(self):
        self.write("one", """
        (import-from .macros compile/one-lazy)
        (one-lazy read)
        """)
        mod = importlib.import_module("lazy_rel.one")
        self.assertEqual(demand_call(mod.read), 7)


    def test_two_imports_of_one_leaf_bind_it_once(self):
        self.write("two", """
        (import-from .macros compile/two-lazy)
        (two-lazy read)
        """)
        mod = importlib.import_module("lazy_rel.two")
        self.assertEqual(demand_call(mod.read), 7)


# The end.
