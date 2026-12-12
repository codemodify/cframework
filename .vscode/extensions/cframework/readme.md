# cframework colours for VS Code

Adds to VS Code's own C colours: cframework's packages (`strings.Format`), types (`int32`, `PointRef`), built-ins (`len`,
`at`, `append`), errors, `nil`, and the `{}` in format strings. It works in `.c` and `.h` files and in C blocks in markdown.

Open the repo's folder in VS Code, trust it, and in the Extensions view search `@recommended`: cframework is listed for
this workspace, with a button to install it. VS Code then loads it from this folder, for this folder only. After changing
a file in `syntaxes/`, run "Developer: Reload Window".

- `syntaxes/cframework.tmLanguage.json`: packages, types, built-ins, errors. A new package is added to its lists here.
- `syntaxes/placeholders.tmLanguage.json`: `{}` inside strings.
