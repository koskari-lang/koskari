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
koskari.extras.sphinx.autodoc

Custom Sphinx autodocumenters for Koskari object instances

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from sphinx.ext.autodoc import (
    AttributeDocumenter, ClassDocumenter, DataDocumenter, DecoratorDocumenter,
    ExceptionDocumenter, FunctionDocumenter, MethodDocumenter,
    PropertyDocumenter)

from .partition import is_callable_instance
from .rst import layout_peers_lines, syntax_accepts_lines


_KOS_PRIORITY = 15


def _binding_name(obj):
    """
    Prefer Koskari symbol name over the Python module attribute
    """

    name = getattr(obj, 'name', None)
    if name is None:
        return None
    text = str(name)
    if text:
        return text
    return None


def facet_binding(documenter):
    """
    The name a documented object is bound under, when it is being
    documented as one facet of a name by bind_module_member

    :param documenter: Documenter instance
    :return: the binding name, or None for any other use
    """

    return getattr(documenter, 'kos_binding', None)


class KosFunctionDocumenter(FunctionDocumenter):
    """
    Document koskari.lib.Function, or an instance that is called like
    a function, as a Python function
    """

    priority = _KOS_PRIORITY

    @classmethod
    def can_document_member(cls, member, membername, isattr, parent):
        from koskari.lib import Function

        if isinstance(member, Function):
            return True
        return is_callable_instance(member)

    def format_name(self):
        kos_name = facet_binding(self) or _binding_name(self.object)
        if kos_name is not None:
            return kos_name
        return super().format_name()

    def format_signature(self, **kwargs):
        try:
            return super().format_signature(**kwargs)
        except (TypeError, ValueError):
            return ''


class KosHeadingDocumenter(DataDocumenter):
    """
    A binding documented under a plain reST subsection, since the py
    domain cannot represent a name with a slash in it. Subclasses say
    what they document and how its name and content read
    """

    def format_signature(self, **kwargs):
        return ''


    def add_directive_header(self, sig):
        sourcename = self.get_sourcename()
        name = self.format_name()
        self.add_line('', sourcename)

        if facet_binding(self) is None:
            self.add_line(name, sourcename)
            self.add_line('~' * len(name), sourcename)
            return

        # one facet of a name that already has its heading: label the
        # facet with its binding, and write the content flush beneath.
        # The empty comment ends the rubric, so a docstring that opens
        # indented is not read as the rubric's own content
        self.add_line(f'.. rubric:: ``{name}``', sourcename)
        self.add_line('', sourcename)
        self.add_line('..', sourcename)
        self.content_indent = ''


class KosSyntaxDocumenter(KosHeadingDocumenter):
    """
    Document koskari.syntax.Syntax with accepted pattern arms
    """

    objtype = 'kosyntax'
    priority = _KOS_PRIORITY
    titles_allowed = True

    @classmethod
    def can_document_member(cls, member, membername, isattr, parent):
        from koskari.syntax import Syntax

        if isinstance(member, Syntax):
            return True
        return False

    def format_name(self):
        kos_name = facet_binding(self) or _binding_name(self.object)
        if kos_name is not None:
            return kos_name
        return super().format_name()

    def add_content(self, more_content=None):
        super().add_content(more_content)
        for line in syntax_accepts_lines(self.object):
            self.add_line(line, self.get_sourcename())


class KosLayoutDocumenter(KosHeadingDocumenter):
    """
    Document reader Layout instances with peer heads
    """

    objtype = 'kolayout'
    priority = _KOS_PRIORITY
    titles_allowed = True

    @classmethod
    def can_document_member(cls, member, membername, isattr, parent):
        from koskari.layout import Layout

        if isinstance(member, Layout):
            return True
        return False

    def format_name(self):
        binding = facet_binding(self)
        if binding is not None:
            return binding

        head = getattr(self.object, 'head', None)
        if head is not None:
            text = str(head)
            if text:
                return text
        return super().format_name()

    def add_content(self, more_content=None):
        super().add_content(more_content)
        for line in layout_peers_lines(self.object):
            self.add_line(line, self.get_sourcename())


def member_documenter_classes(registry):
    """
    Documenter classes used when scanning koskari.builtins members

    Sphinx 9's default autodoc registry may omit legacy stock documenters;
    include them explicitly so C callables, types, and exceptions render

    :param registry: Sphinx build registry
    :return: list of Documenter subclasses
    """

    classes = [
        ExceptionDocumenter,
        ClassDocumenter,
        KosFunctionDocumenter,
        KosSyntaxDocumenter,
        KosLayoutDocumenter,
        PropertyDocumenter,
        AttributeDocumenter,
        MethodDocumenter,
        FunctionDocumenter,
        DecoratorDocumenter,
        DataDocumenter,
    ]
    for cls in registry.documenters.values():
        if cls not in classes:
            classes.append(cls)
    return classes


def bind_module_member(documenter, name, value, module):
    """
    Attach a module binding without parse_name/import_object, as one
    facet of the name it belongs to

    :param documenter: legacy Documenter instance
    :param name: module attribute name
    :param value: bound object
    :param module: the loaded module that holds the binding
    """

    full_name = f'{module.__name__}.{name}'
    documenter.modname = module.__name__
    documenter.objpath = [name]
    documenter.fullname = full_name
    documenter.object = value
    documenter.object_name = name
    documenter.kos_binding = name
    documenter.parent = module
    documenter.module = module

    if isinstance(documenter, ClassDocumenter):
        if isinstance(value, type) and hasattr(value, '__name__'):
            documenter.doc_as_attr = documenter.objpath[-1] != value.__name__
        else:
            documenter.doc_as_attr = True


def pick_documenter(member, membername, isattr, parent, registry):
    """
    Choose the highest-priority documenter for a builtins member

    :param member: object to document
    :param membername: attribute name on koskari.builtins
    :param isattr: True when documented as attribute not routine
    :param parent: ModuleDocumenter instance for koskari.builtins
    :param registry: Sphinx build registry
    :return: Documenter subclass, or None
    """

    classes = [
        cls
        for cls in member_documenter_classes(registry)
        if cls.can_document_member(member, membername, isattr, parent)]
    if not classes:
        return None
    classes.sort(key=lambda cls: cls.priority)
    return classes[-1]


def register_autodocumenters(app):
    """
    Register Koskari autodocumenters on a Sphinx application

    :param app: Sphinx application instance
    """

    app.add_autodocumenter(KosFunctionDocumenter, override=False)
    app.add_autodocumenter(KosSyntaxDocumenter, override=False)
    app.add_autodocumenter(KosLayoutDocumenter, override=False)


# The end.
