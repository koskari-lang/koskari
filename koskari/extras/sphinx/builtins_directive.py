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
koskari.extras.sphinx.builtins_directive

Sphinx directives that document a Koskari module grouped by name: every
binding of a name, its runtime value and its compile, layout, match and
fence forms, is shown together under that name as its facets.

kos-module takes the module to document; kos-builtins is the same
directive applied to koskari.builtins.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from importlib import import_module

from docutils import nodes
from sphinx.ext.autodoc import ModuleDocumenter
from sphinx.ext.autodoc.directive import (
    DocumenterBridge, parse_generated_content, process_documenter_options)
from sphinx.util.docutils import SphinxDirective

from .autodoc import bind_module_member, pick_documenter
from .partition import (
    collect_builtins_members, collect_module_members, partition_members)


class KosModuleDirective(SphinxDirective):
    """
    Document a Koskari module by name, each name gathering its runtime,
    compile, layout, match and fence bindings as facets. The argument is
    the module's dotted name. A module that declares its exports is
    documented by them
    """

    has_content = False
    required_arguments = 1
    optional_arguments = 0


    def find_module(self):
        """
        Import the module the directive names

        :return: the module object
        :raises: a directive error when the import fails
        """

        modname = self.arguments[0]
        try:
            return import_module(modname)
        except Exception as exc:
            raise self.error(
                f"{self.name}: cannot import {modname}: {exc}") from exc


    def find_members(self, module):
        """
        The (name, value) pairs to document from the module
        """

        return collect_module_members(module)


    def run(self):
        """
        Build docutils nodes for the module's reference
        """

        _, lineno = self.get_source_info()
        reporter = self.state.document.reporter

        module = self.find_module()
        sections = partition_members(self.find_members(module))

        options = process_documenter_options(
            ModuleDocumenter,
            self.config,
            dict(self.options))

        bridge = DocumenterBridge(
            self.env,
            reporter,
            options,
            lineno,
            self.state)

        parent = ModuleDocumenter(bridge, module.__name__)

        out = []
        for title, stems in sections:
            section = nodes.section()
            section += nodes.title(text=title)

            for stem, facets in stems:
                entry = self.stem_node(stem, facets, bridge, parent, module)
                if entry is not None:
                    section += entry

            if len(section) > 1:
                self.note_section(section, title)
                out.append(section)

        return out


    def note_section(self, section, title):
        """
        Give a section built here its name and a document-unique id
        """

        section['names'].append(nodes.fully_normalize_name(title))
        self.state.document.note_implicit_target(section, section)


    def stem_node(self, stem, facets, bridge, parent, module):
        """
        The section for one name: its heading, then each of its facets

        :param stem: the unprefixed name
        :param facets: list of (facet, name, value) in documented order
        :param bridge: shared DocumenterBridge template for options
        :param parent: ModuleDocumenter for the module
        :param module: the loaded module
        :return: a section node, or None when no facet produced content
        """

        entry = nodes.section()
        entry += nodes.title(text=stem)

        for _facet, name, value in facets:
            for child in self.facet_nodes(name, value, bridge, parent, module):
                entry += child

        if len(entry) == 1:
            return None

        self.note_section(entry, stem)
        return entry


    def facet_nodes(self, name, value, bridge, parent, module):
        """
        Document one binding via legacy autodoc documenters

        Names like compile/set! do not match py_ext_sig_re, so the object is
        bound directly and _generate is invoked without parse_name/import_object

        :param name: the binding name as the module delivers it
        :param value: bound object
        :param bridge: shared DocumenterBridge template for options
        :param parent: ModuleDocumenter for the module
        :param module: the loaded module
        :return: list of docutils nodes
        """

        doccls = pick_documenter(
            value, name, False, parent, self.env._registry)
        if doccls is None:
            doccls = pick_documenter(
                value, name, True, parent, self.env._registry)
        if doccls is None:
            return []

        full_name = f'{module.__name__}.{name}'
        member_bridge = DocumenterBridge(
            self.env,
            bridge._reporter,
            bridge.genopt,
            bridge.lineno,
            bridge.state)
        documenter = doccls(member_bridge, full_name)
        bind_module_member(documenter, name, value, module)
        documenter._generate(
            more_content=None,
            real_modname=module.__name__,
            check_module=False,
            all_members=False)
        if not member_bridge.result:
            return []

        for fn in member_bridge.record_dependencies:
            self.state.document.settings.record_dependencies.add(fn)

        return parse_generated_content(
            self.state,
            member_bridge.result,
            documenter)


class KosBuiltinsDirective(KosModuleDirective):
    """
    Document all koskari.builtins bindings by name. Takes no argument;
    every binding is documented, whatever module defined it
    """

    required_arguments = 0


    def find_module(self):
        import koskari.builtins as builtins_module
        return builtins_module


    def find_members(self, module):
        return collect_builtins_members(module)


# The end.
