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
tests.reproducers.externs_fixture

A test case that writes Koskari modules into a directory on sys.path
and imports them through the import hook, for a macro defined in one
module and used in another

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import importlib
import os
import shutil
import sys
import tempfile
import unittest

from textwrap import dedent

from koskari.importer import install, uninstall


class ModulesCase(unittest.IsolatedAsyncioTestCase):
    """
    Harness writing .ki modules into a throwaway directory on sys.path
    """

    def setUp(self):
        uninstall()
        install()
        self.tmpdir = tempfile.mkdtemp(prefix='koskari_externs_')
        self.written = []
        sys.path.insert(0, self.tmpdir)


    def tearDown(self):
        uninstall()
        install()
        sys.path.remove(self.tmpdir)
        for name in self.written:
            sys.modules.pop(name, None)
        shutil.rmtree(self.tmpdir, ignore_errors=True)


    def write(self, name, src):
        """
        Write one .ki module, named so that the teardown forgets it
        """

        self.written.append(name)
        path = os.path.join(self.tmpdir, name + '.ki')
        with open(path, 'w', encoding='utf-8') as out:
            out.write(dedent(src))
        importlib.invalidate_caches()
        return path


    def module(self, name, src):
        """
        Write one .ki module and import it
        """

        self.write(name, src)
        return importlib.import_module(name)


# The end.
