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
koskari.extras.sphinx.partition

Group a module's members for structured API documentation. A
name can be bound in more than one way: bare as a runtime value, and
under a prefix as a compile-time form, a layout, a matcher or a fence.
The bindings that share an unprefixed name are documented together
under it, each as one facet of that name.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


import inspect
from types import BuiltinFunctionType, FunctionType


# the facets of a name in the order they are documented, each with the
# prefix its binding carries
FACET_PREFIXES = (
    ('runtime', ''),
    ('compile', 'compile/'),
    ('layout', 'layout/'),
    ('match', 'match/'),
    ('fence', 'fence/'),
)

SECTION_TITLES = ('Forms and functions', 'Types', 'Exceptions')

OMIT_MEMBER_NAMES = frozenset({
    'True',
    'False',
    'None',
    'nil',
    'NotImplemented',
    'Ellipsis',
    'ellipsis',
})

SKIP_TYPE_NAMES = frozenset({
    'bool',
    'NoneType',
    'NilType',
    'ellipsis',
})


def collect_builtins_members(builtins_module=None):
    """
    Return (name, value) pairs from koskari.builtins excluding dunder names

    :param builtins_module: module object, or None to import koskari.builtins
    :return: list of (str, object) tuples
    """

    if builtins_module is None:
        import koskari.builtins as builtins_module

    out = []
    for name in dir(builtins_module):
        if name.startswith('__'):
            continue
        try:
            value = getattr(builtins_module, name)
        except AttributeError:
            continue
        out.append((name, value))
    return out


def collect_module_members(module):
    """
    Return the (name, value) pairs a module offers for documentation

    A module that declares its exports is documented by its __all__,
    which for a Koskari module holds every binding of each exported
    name. Any other module is documented by the bindings it holds that
    are not dunder names, leaving out a function or class that says it
    was defined in another module.

    :param module: module object
    :return: list of (str, object) tuples
    """

    exported = getattr(module, '__all__', None)
    if exported is not None:
        names = [str(name) for name in exported]
    else:
        names = [name for name in dir(module) if not name.startswith('__')]

    out = []
    for name in names:
        try:
            value = getattr(module, name)
        except AttributeError:
            continue
        if exported is None and _defined_elsewhere(value, module):
            continue
        out.append((name, value))
    return out


def _defined_elsewhere(value, module):
    """
    True when a function or class names a module other than this one as
    where it was defined. A value of any other kind cannot say, and is
    taken as the module's own
    """

    from koskari.lib import Function

    if not isinstance(
            value, (type, Function, FunctionType, BuiltinFunctionType)):
        return False

    origin = getattr(value, '__module__', None)
    return origin is not None and origin != module.__name__


def _nil_type():
    """
    Return the type of the koskari nil singleton, or None if unavailable
    """

    try:
        from koskari.lib import nil
    except ImportError:
        return None
    return type(nil)


def should_omit_member(name, value):
    """
    True when a binding is a constant-resolution fallback, not API surface

    :param name: module attribute name
    :param value: bound object
    :return: bool
    """

    if name in OMIT_MEMBER_NAMES:
        return True

    if isinstance(value, bool):
        return True

    if value is None:
        return True

    nil_type = _nil_type()
    if nil_type is not None and isinstance(value, nil_type):
        return True

    if value is NotImplemented:
        return True

    if value is Ellipsis:
        return True

    return False


def should_skip_type_documentation(typeobj):
    """
    True when a type object is only a constant/singleton carrier

    :param typeobj: type
    :return: bool
    """

    if typeobj in (bool, type(None)):
        return True

    if typeobj.__name__ in SKIP_TYPE_NAMES:
        return True

    nil_type = _nil_type()
    if nil_type is not None and typeobj is nil_type:
        return True

    return False


def _is_predicate(value):
    from koskari.types import BuiltinPredicate, TypePredicate

    return isinstance(value, (TypePredicate, BuiltinPredicate))


def _is_callable_member(value):
    from koskari.lib import Function

    if isinstance(value, Function):
        return True

    if inspect.isroutine(value):
        return True

    if isinstance(value, (FunctionType, BuiltinFunctionType)):
        return True

    return is_callable_instance(value)


def is_callable_instance(value):
    """
    True for an object that is called like a function but is neither
    one nor a type: an instance of a class with a __call__, such as
    the help binding. Syntax, Layout and predicate objects have
    documentation of their own and are refused

    :param value: bound object
    :return: bool
    """

    from koskari.layout import Layout
    from koskari.syntax import Syntax

    if isinstance(value, (type, Syntax, Layout)) or _is_predicate(value):
        return False

    if inspect.isroutine(value):
        return False

    return callable(value)


def _classify_member(name, value):
    """
    Return bucket key or None to skip unknown non-API values

    :param name: module attribute name
    :param value: bound object
    :return: str bucket key or None
    """

    from koskari.layout import Layout
    from koskari.syntax import Syntax

    if isinstance(value, Syntax):
        return 'compile'

    if isinstance(value, Layout):
        return 'reader'

    if _is_predicate(value):
        return 'runtime_callables'

    if isinstance(value, type):
        try:
            if issubclass(value, BaseException):
                return 'runtime_exceptions'
        except TypeError:
            pass
        if should_skip_type_documentation(value):
            return None
        return 'runtime_types'

    if _is_callable_member(value):
        return 'runtime_callables'

    return None


def binding_stem(name):
    """
    Split a binding name into its unprefixed name and its facet

    :param name: module attribute name, such as cond or compile/cond
    :return: (stem, facet), the facet one of the FACET_PREFIXES keys
    """

    for facet, prefix in FACET_PREFIXES:
        if prefix and name.startswith(prefix) and len(name) > len(prefix):
            return name[len(prefix):], facet
    return name, 'runtime'


def group_by_stem(members):
    """
    Gather the documented bindings that share an unprefixed name

    A binding that is a constant fallback, or of a kind that is not
    documented, is left out, and so is a name left with no facet.

    :param members: iterable of (name, value) pairs
    :return: dict of stem -> list of (facet, name, value), the list in
        FACET_PREFIXES order
    """

    order = {facet: at for at, (facet, _prefix) in enumerate(FACET_PREFIXES)}
    stems = {}

    for name, value in members:
        if should_omit_member(name, value):
            continue
        if _classify_member(name, value) is None:
            continue
        stem, facet = binding_stem(name)
        stems.setdefault(stem, []).append((facet, name, value))

    for facets in stems.values():
        facets.sort(key=lambda found: order[found[0]])
    return stems


def stem_section(facets):
    """
    The section a name is documented in, taken from its runtime facet: a
    type goes under Types, an exception under Exceptions, and anything
    else, a name with no runtime facet included, under Forms and
    functions

    :param facets: list of (facet, name, value) for one stem
    :return: one of SECTION_TITLES
    """

    for facet, name, value in facets:
        if facet != 'runtime':
            continue
        bucket = _classify_member(name, value)
        if bucket == 'runtime_types':
            return 'Types'
        if bucket == 'runtime_exceptions':
            return 'Exceptions'
    return 'Forms and functions'


def partition_members(members):
    """
    Partition a module's members into documentation sections of names

    :param members: iterable of (name, value) pairs
    :return: list of (section_title, stems), the stems a sorted list of
        (stem, facets) and facets a list of (facet, name, value)
    """

    sections = {title: [] for title in SECTION_TITLES}
    for stem, facets in sorted(group_by_stem(members).items()):
        sections[stem_section(facets)].append((stem, facets))

    return [(title, sections[title]) for title in SECTION_TITLES]


# The end.
