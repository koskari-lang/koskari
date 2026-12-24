"""
Sphinx configuration for Koskari user documentation.
"""


import os
import sys
import koskari  # noqa: F401


def load_setup():
    from configparser import ConfigParser

    global project
    global release
    global version
    global author
    global copyright

    conf = ConfigParser()
    conf.read([os.path.join('..', 'setup.cfg')])
    metadata = conf['metadata']

    project = metadata['name']
    release = metadata['version']
    version = '.'.join(release.split('.')[:2])
    author = metadata['author']
    copyright = f"{metadata['copyright_years']}, {author}"


load_setup()


sys.path.insert(0, os.path.abspath('..'))


# koskari.lib registers some functions under their Koskari names, which
# the Python domain cannot represent. Its page shows the Python-valid
# names only; koskari.builtins documents every name as it is delivered.
def skip_member(app, what, name, obj, skip, options):
    if name and name.startswith('koskari.bootstrap'):
        return True

    module = app.env.current_document.autodoc_module
    if module == 'koskari.lib' and name and not name.isidentifier():
        return True

    return skip


# Module docstrings carry a GPL header with `:author:` and `:license:`
# fields. These are per-file bookkeeping, not documentation, so they are
# dropped from every rendered module page.
_HEADER_FIELDS = (':author:', ':license:')


def strip_header_fields(app, what, name, obj, options, lines):
    if what != 'module':
        return
    lines[:] = [
        line for line in lines
        if not line.strip().startswith(_HEADER_FIELDS)
    ]


def setup(app):
    app.connect('autodoc-skip-member', skip_member)
    app.connect('autodoc-process-docstring', strip_header_fields)


extensions = [
    'koskari.extras.sphinx',
    'myst_parser',
    'sphinx.ext.autodoc',
    'sphinx.ext.autosummary',
    'sphinx.ext.intersphinx',
    'sphinx.ext.napoleon',
    'sphinx_design',
    'sphinx_sitemap',
    'sphinxcontrib.mermaid',
]

templates_path = ['_templates']
exclude_patterns = [
    'agents', 'build', 'Thumbs.db', '.DS_Store',
    # the corpus is served through the MCP server, not the site
    'corpus',
    # agent instruction files are not pages
    '**/CLAUDE.md',
]

root_doc = 'index'

html_theme = 'sphinx_rtd_theme'
html_theme_options = {
    'logo_only': True,
    'navigation_depth': 2,
    'collapse_navigation': True,
    'titles_only': True,
    'includehidden': True,
}
html_static_path = ['_static']
html_css_files = ['docs.css']
html_favicon = '../koskari/assets/koskari-icon.svg'
html_logo = '../koskari/assets/koskari-lockup-64.png'

# The docs are published at the root of docs.koskari.org. This drives
# canonical URLs and the sitemap.
html_baseurl = 'https://docs.koskari.org/'

# Files copied to the root of the site as they are.
html_extra_path = ['robots.txt']

# The site has no language or version prefix, so a sitemap URL is the
# base URL and the page's own path. The generated index and search
# pages are left out.
sitemap_url_scheme = '{link}'
sitemap_excludes = [
    'genindex/',
    'py-modindex/',
    'search/',
]

source_suffix = {
    '.rst': 'restructuredtext',
    '.md': 'markdown',
}

intersphinx_mapping = {
    'python': ('https://docs.python.org/3', None),
}

myst_enable_extensions = [
    'colon_fence',
    'deflist',
    'linkify',
    'substitution',
]

# {{ release }} in a page is the version this build documents.
myst_substitutions = {
    'release': release,
}

myst_fence_as_directive = [
    'mermaid',
]

# Generate anchor slugs for headings h1-h4 so intra- and cross-page
# `[text](path#slug)` links resolve (used heavily by the VM reference).
myst_heading_anchors = 4

mermaid_version = '10.9.1'

autosummary_generate = True

autodoc_default_options = {
    'members': True,
    'undoc-members': True,
    'show-inheritance': True,
}

suppress_warnings = [
    'autodoc.duplicate_object',
]

# The end.
