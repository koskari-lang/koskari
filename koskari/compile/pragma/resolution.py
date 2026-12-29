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
koskari.compile.pragma.resolution

Resolution pragma protocol and implementations: Koskari, Scheme, Coffee modes.
Pluggable name-resolution semantics for the compiler.

:author: Christopher O'Brien <obriencj@preoccupied.net>
:license: GNU General Public License v3
"""


from typing import Optional, Protocol, Tuple

from ...exceptions import CompilerError
from ...hygiene import candidates
from ...lib import Code, FunctionSpec, NamespaceSpec, symbol


def _function_codes(code):
    """
    The Codes of the function constants in code's pool and in the
    pools of the asides code runs, which are part of code and no
    functions themselves
    """

    for const in (code.constants_pool or ()):
        if isinstance(const, FunctionSpec) and const.code is not None:
            yield const.code
        elif isinstance(const, Code):
            yield from _function_codes(const)


def _unique_append(lst, val):
    """
    Append val to lst only if not already present
    """

    # We don't worry about the 0/False/1/True overlap in this case,
    # because we're just using it for ordered name collecting
    if val not in lst:
        lst.append(val)


def _in_module_scope(fragment):
    """
    Whether fragment compiles at module scope: it is no frame or inline
    scope itself and none is open around it, so its declarations are
    module bindings
    """

    if fragment.function_scope or fragment.collector_scope:
        return False
    compiler = fragment.compiler
    return compiler is None or not compiler.lexical_stack


def _spellings(fragment):
    """
    The spellings of the names a fragment declares, binds globally or
    reads from another module, as a Code spells them
    """

    return [str(n) for n in fragment.declares] + [
        str(n) for n in fragment._request_global] + [
        str(e.sym) for e in fragment.externs]


def _conflict_message(fragment, name, earlier_kind):
    """
    The local-or-global conflict message for name, a symbol, naming
    the earlier declaration by its kind ("local" or "global") and the
    line the fragment recorded for it, when it recorded one
    """

    earlier = fragment.declare_positions.get(name)
    where = (f"at line {earlier[0]}" if earlier is not None
             else "earlier")
    return (f"{str(name)!r} cannot be both local and global in the"
            f" same scope: declared {earlier_kind} {where}")


class ResolutionPragma(Protocol):
    """
    Protocol for resolution semantics during compilation
    """

    def on_write(self, fragment, name, *, position=None):
        """
        Invoked when a write (setq, delq, inplace) is encountered
        """
        ...


    def on_declare(self, fragment, name, *, position=None):
        """
        Invoked when a name is declared (define, params, bindings)
        """
        ...


    def on_explicit_global(self, fragment, name, *, position=None):
        """
        Invoked when a name is explicitly declared global (global var)
        """
        ...


    def on_request_var(self, fragment, name, *, position=None):
        """
        Invoked when a closure read is requested (name not yet declared)
        """
        ...


    def exit_function(self, fragment, ancestors):
        """
        Invoked when a function body has compiled whole, with the
        fragments still open around it, outermost first
        """
        ...


    def defers(self, fragment) -> bool:
        """
        Whether a scope that has closed completes only when the scopes
        around it are whole
        """
        ...


    def closure_names(self, fragment):
        """
        The symbols a fragment closes over
        """
        ...


    def build_namespace_spec(self, fragment) -> NamespaceSpec:
        """
        Build NamespaceSpec from fragment buckets; the names stay atoms
        until lowering spells them
        """
        ...


    def validate_tree(self, code, ancestor_nspecs, mode, is_root=False):
        """
        Recursively validate requests_for_write for nested function Codes
        """
        ...


    def cpool_merge(self, fragment, inner_nspec, inner_write_syms):
        """
        Merge inner Code's closure and write needs into fragment
        """
        ...


    def get_write_position(self, fragment, name) -> Optional[Tuple]:
        """
        Return (line, col) for the first write to name, an atom, in
        fragment, or None
        """
        ...


    def get_request_for_write_syms(self, code) -> Tuple:
        """
        Return the atoms that require write capability for the given
        Code, as the fragment settled them. Compile-time only; tracked
        by pragma keyed by Code id.
        """
        ...


class KoskariPragma:
    """
    Strict resolution: explicit declaration required before write.
    Writes to undeclared names raise at validation time.
    """

    def __init__(self):
        # Map code_id -> source fragment for validation-time position lookup
        self._code_to_fragment = {}

        # Map code_id -> tuple of names requiring write (compile-time only)
        self._code_request_for_write = {}
        # Map code_id -> fragments lexically enclosing the Code, outermost
        # first, recorded when it was completed
        self._code_ancestors = {}
        # Map id(function fragment) -> [(inline scope fragment, ancestors)]
        # for the let and class bodies compiled inline into that
        # function, validated alongside its Code; inline scopes with no
        # enclosing function are module level and skipped like the root
        self._inline_scopes = {}


    def on_write(self, fragment, name, *, position=None):
        """
        Record a write (setq, delq, inplace) to name, a symbol.
        Adds to requests_for_write unless already declared or global.
        """

        # the fragment records the position itself (write_positions)
        # and carries it through merge, so validation reads it there
        if name not in fragment.declares and name not in fragment._request_global:
            _unique_append(fragment.requests_for_write, name)


    def on_declare(self, fragment, name, *, position=None):
        """
        Record a declaration (define, params, bindings) of name, a
        symbol. Removes name from the read and write requests and adds
        to declares. A name the fragment already pulls from the module
        is the local-or-global conflict, raised at this declaration
        and naming the line of the global one, except at module scope,
        where a declaration and a global request name the same binding
        """

        if name in fragment._request_global:
            if _in_module_scope(fragment):
                fragment._request_global.remove(name)
            else:
                raise CompilerError(
                    _conflict_message(fragment, name, "global"),
                    name, position=position)

        for bucket in (fragment.requests, fragment.requests_for_write):
            if name in bucket:
                bucket.remove(name)

        _unique_append(fragment.declares, name)


    def on_explicit_global(self, fragment, name, *, position=None):
        """
        Record explicit global (global var) of name, a symbol. A name
        the fragment already declares is the local-or-global conflict,
        raised at this declaration and naming the line of the local
        one, except at module scope; removes from requests buckets
        """

        if name in fragment.declares and not _in_module_scope(fragment):
            raise CompilerError(
                _conflict_message(fragment, name, "local"),
                name, position=position)

        for bucket in (fragment.requests, fragment.requests_for_write):
            if name in bucket:
                bucket.remove(name)

        _unique_append(fragment._request_global, name)


    def on_request_var(self, fragment, name, *, position=None):
        """
        Record a closure read request of name, a symbol.
        Adds to requests unless already declared.
        """

        # the fragment records the position itself (request_positions)
        if name not in fragment.declares:
            _unique_append(fragment.requests, name)


    def exit_function(self, fragment, ancestors):
        """
        No-op for Koskari; CoffeePragma places the body's writes
        """

        pass


    def defers(self, fragment):
        """
        Never for Koskari: no declaration is made after a scope closes
        """

        return False


    def closure_names(self, fragment):
        """
        The symbols a fragment closes over: its requests and write
        requests, less its explicit globals, in first-request order
        """

        seen = set(fragment._request_global)
        closure = []
        for n in fragment.requests + fragment.requests_for_write:
            if n not in seen:
                seen.add(n)
                closure.append(n)
        return closure


    def build_namespace_spec(self, fragment) -> NamespaceSpec:
        """
        Build NamespaceSpec from fragment buckets; the names stay atoms
        until lowering spells them
        """

        return NamespaceSpec(
            fragment.name,
            tuple(fragment.declares),
            tuple(self.closure_names(fragment)),
            tuple(fragment._request_global),
            tuple(e.entry() for e in fragment.externs),
        )


    def validate_tree(self, code, ancestor_nspecs, mode, is_root=False):
        """
        Recursively validate that all writes are satisfied.
        Root (module-level) skips validation to allow implicit global.

        A nested Code's enclosing scopes are the fragments that were open
        when it was completed, recorded by register_code_fragment; the
        constant pool says nothing about nesting, since a let's namespace
        spec sits in its enclosing code's pool beside lambdas the let does
        not enclose. ancestor_nspecs is unused and kept for the signature.
        """

        from ..compiler import CompilerMode

        if mode != CompilerMode.FUNCTION:
            return

        nspec = code.namespace_spec
        if nspec is None:
            return

        # Names that satisfy writes: declared or explicitly global in this
        # scope or one that lexically encloses it. Ancestors are read now,
        # not when the Code was built, so a define later in an enclosing
        # body still counts.
        satisfied = set(nspec.local_syms)
        satisfied.update(nspec.global_syms)
        satisfied.update(entry[0] for entry in nspec.extern_syms)
        for ancestor in self._code_ancestors.get(id(code), ()):
            # a class body's declarations are not visible to its
            # methods, so they satisfy nothing a method writes
            if ancestor.collector_scope:
                continue
            satisfied.update(_spellings(ancestor))

        source_frag = self._code_to_fragment.get(id(code))

        if not is_root:
            for name in self.get_request_for_write_syms(code):
                if str(name) not in satisfied:
                    self._raise_unsatisfied_write(
                        source_frag, name, code.filename)

        # the let and class bodies compiled inline into this function:
        # their writes originate there and are checked against the scope
        # itself and its own chain, which this function is part of
        if source_frag is not None:
            for scope, ancestors in self._inline_scopes.get(id(source_frag), ()):
                scope_satisfied = set(_spellings(scope))
                for ancestor in ancestors:
                    scope_satisfied.update(_spellings(ancestor))
                for name in scope.requests_for_write:
                    if name in scope.propagated_writes:
                        continue
                    if str(name) not in scope_satisfied:
                        self._raise_unsatisfied_write(
                            scope, name, code.filename)

        # Recurse into nested function Codes; the pool is only how they
        # are found, each carries its own recorded ancestry
        for inner in _function_codes(code):
            self.validate_tree(inner, (), mode, is_root=False)


    def _raise_unsatisfied_write(self, fragment, name, filename=None):
        pos = self.get_write_position(fragment, name)
        raise CompilerError(
            f"Cannot write to {str(name)!r}: not declared in this scope"
            " or any enclosing scope. Use var for a local or"
            " global var for a global.",
            name,
            position=pos,
            filename=filename)


    def cpool_merge(self, fragment, inner_nspec, inner_write_syms):
        """
        Merge inner Code's closure and write needs into outer fragment.
        Called during complete() when scanning for nested FunctionSpecs.

        A write copied up this way keeps the closure chain honest but is
        validated where it originated, against that Code's own lexical
        chain; here it is marked propagated so the outer validation skips
        it. A name the outer body also writes itself stays a write of the
        outer's own.
        """

        # the inner Code records its closure names as str; each becomes
        # the symbol of that name as it enters the outer fragment, while
        # its write names are the atoms the inner fragment settled. A
        # class body's own declarations are not visible to the functions
        # defined in it, so the body captures the name from its
        # enclosing scope even when it declares the same name itself.
        for name in inner_nspec.closure_syms:
            sym = symbol(name)
            if fragment.collector_scope or sym not in fragment.declares:
                _unique_append(fragment.requests, sym)

        for sym in (inner_write_syms or ()):
            if sym not in fragment.requests_for_write:
                _unique_append(fragment.propagated_writes, sym)
            self.on_write(fragment, sym)


    def get_write_position(self, fragment, name) -> Optional[Tuple]:
        """
        Return (line, col) for the first write to name, an atom, in
        fragment, or None
        """

        if fragment is None:
            return None
        return fragment.write_positions.get(name)


    def get_request_for_write_syms(self, code) -> Tuple:
        """
        Return the atoms that require write capability for the given
        Code, as the fragment settled them. Compile-time only; tracked
        by pragma keyed by Code id.
        """

        return self._code_request_for_write.get(id(code), ())


    def close(self):
        """
        Drop the fragment records once the root Code is complete. The
        records are compile-time only, and every fragment holds this
        resolution back, so keeping them would keep each fragment's
        instructions, and the function code they carry as constants,
        alive until a cyclic GC pass
        """

        self._code_to_fragment.clear()
        self._code_request_for_write.clear()
        self._code_ancestors.clear()
        self._inline_scopes.clear()


    def register_code_fragment(self, code, fragment, ancestors=()):
        """
        Register source fragment for a Code (position lookup during
        validation) and the fragments lexically enclosing it, outermost
        first, as they stood open when the Code was completed
        """

        self._code_to_fragment[id(code)] = fragment
        self._code_request_for_write[id(code)] = tuple(
            n for n in fragment.requests_for_write
            if n not in fragment.propagated_writes)
        self._code_ancestors[id(code)] = tuple(ancestors)


    def register_scope_fragment(self, fragment, ancestors=()):
        """
        Register an inline scope (a let or class body) that closed with
        ``ancestors`` open around it, outermost first. Its own writes are
        validated with the Code of the innermost enclosing function; a
        scope with no enclosing function is module level, where writes
        may be implicit globals, and is not registered
        """

        for ancestor in reversed(ancestors):
            if ancestor.function_scope:
                self._inline_scopes.setdefault(id(ancestor), []).append(
                    (fragment, tuple(ancestors)))
                return


    def inline_scopes(self, fragment):
        """
        The inline scopes registered under a function fragment, as
        (scope, ancestors) pairs in the order they closed
        """

        return tuple(self._inline_scopes.get(id(fragment), ()))


class SchemePragma(KoskariPragma):
    """
    Scheme-like: unsatisfied writes promote to global.
    No compile-time error on undeclared writes; runtime resolves from module.
    """

    def validate_tree(self, code, ancestor_nspecs, mode, is_root=False):
        """
        Scheme-like: allow unsatisfied writes; runtime promotes to global.
        """

        from ..compiler import CompilerMode

        if mode != CompilerMode.FUNCTION:
            return

        nspec = code.namespace_spec
        if nspec is None:
            return

        # No strict validation: unsatisfied writes resolve as implicit global
        # at runtime via ns_init_syms fallback to mdl_ns_borrow_ref

        # Recurse into nested function Codes
        for inner in _function_codes(code):
            self.validate_tree(inner, (), mode, is_root=False)


def declared_around(name, scope, ancestors):
    """
    Whether a write to name, a symbol, in scope has a declaration to
    go to: scope's own, under a spelling the name may resolve to, or
    that of a fragment open around it. A class body's declarations
    are not visible to the scopes inside it, and the module is no
    fragment around anything, so neither answers for a write

    :param name: the written symbol
    :param scope: the fragment the write is recorded in
    :param ancestors: the fragments open around scope
    """

    spellings = candidates(name)
    for fragment in (scope, *ancestors):
        if fragment.collector_scope and fragment is not scope:
            continue
        for spelling in spellings:
            if spelling in fragment.declares \
               or spelling in fragment._request_global:
                return True
    return False


class CoffeePragma(KoskariPragma):
    """
    Every scope is one a write can declare in. A write goes to the
    nearest enclosing declaration of its name, short of the module;
    with none, it is a declaration in the scope it is written in. var
    declares in its own scope only, and global var makes the name the
    module's.

    Writes are recorded as KoskariPragma records them. A declaration
    anywhere in an enclosing scope answers for a write, so a write is
    placed only when the outermost scope around it closes, and a
    scope holding an unplaced write is deferred until then.
    """

    def __init__(self):
        super().__init__()
        # (scope fragment, ancestors) for each scope that closed
        # inside another while holding a write it does not declare,
        # the ancestors outermost first, until the outermost closes
        self.unplaced = []


    def on_explicit_global(self, fragment, name, *, position=None):
        """
        Record explicit global (global var) of name, a symbol. A name
        the fragment already writes is the local-or-global conflict:
        the write is a declaration unless one was made ahead of it
        """

        if name in fragment.requests_for_write \
           and not _in_module_scope(fragment):
            written = fragment.write_positions.get(name)
            where = (f"at line {written[0]}" if written is not None
                     else "earlier")
            raise CompilerError(
                f"{str(name)!r} cannot be both local and global in the"
                f" same scope: written {where}",
                name, position=position)

        super().on_explicit_global(fragment, name, position=position)


    def exit_function(self, fragment, ancestors):
        """
        A function body closed: place its writes or hold them
        """

        self.close_writes(fragment, ancestors)


    def register_scope_fragment(self, fragment, ancestors=()):
        """
        Register an inline scope as KoskariPragma does, then place its
        writes or hold them
        """

        super().register_scope_fragment(fragment, ancestors)
        self.close_writes(fragment, ancestors)


    def close_writes(self, scope, ancestors):
        """
        Place the writes of scope and of every scope that closed
        inside it when nothing is open around it; otherwise hold the
        ones it does not declare until the outermost scope closes

        :param scope: the fragment of the scope that closed
        :param ancestors: the fragments open around it, outermost first
        """

        if not ancestors:
            self.place_writes(scope)
        elif scope.requests_for_write:
            self.unplaced.append((scope, tuple(ancestors)))


    def defers(self, fragment):
        """
        Whether fragment, or a scope that closed inside it, holds an
        unplaced write: what it declares is not known yet
        """

        for scope, ancestors in self.unplaced:
            if scope is fragment:
                return True
            if any(outer is fragment for outer in ancestors):
                return True
        return False


    def place_writes(self, outermost):
        """
        Declare each unplaced write of outermost and of the scopes
        that closed inside it in the scope it was written in, unless a
        scope around the write declares the name. Outer scopes go
        first, so a declaration a write makes there answers for the
        writes inside it. A write the scope holds for another scope's
        declaration, propagated_writes, is not its own to place, and
        neither is a name a macro template wrote: with no declaration
        around it, that one is its origin module's

        :param outermost: a scope fragment with nothing open around it
        """

        held = [(outermost, ())]
        rest = []
        for record in self.unplaced:
            if record[1][0] is outermost:
                held.append(record)
            else:
                rest.append(record)
        self.unplaced = rest
        held.sort(key=lambda record: len(record[1]))

        for scope, ancestors in held:
            for name in tuple(scope.requests_for_write):
                if name in scope.propagated_writes:
                    continue
                if name.origin is not None:
                    continue
                if not declared_around(name, scope, reversed(ancestors)):
                    scope.declare_var(
                        name, position=scope.write_positions.get(name))


    def close(self):
        super().close()
        self.unplaced.clear()


# The end.
