# RULES FOR WORKING ON WINE
## All of these rules must be strictly followed and must not be ignored.

1. Periodically check for changes in these rules.
2. Research on the internet comes first, then the coding at all times.
3. Visual inspection must always be done with a separate agent.
4. Debugging for any program worked on always stays on.
5. Do your best to split up large work to several agents. This rule is to be passed to the agents themselves as well.
6. Always keep written code the smallest, without affecting functionality.
7. Do not require dependencies. You may however write a custom function to act as a replacement for the dependency. If you do intend to use a separate dependency, always ask for permission first, clearly stating why a custom function cannot be written and why you must require a specific dependency.
8. Always check for licensing when working with dependencies.
9. Any fixes or additions made here are never program specific and must be made a global change.
10. Check if the official wine stable release has any updates. If there are, carefully look through all of the changes and implement them here, without conflicting your fixes / added lines or files.
11. For versioning, use this scheme: (Cloned official wine version).(feature release).(bug fix release). For example, if the official wine stable version is 11.0, the version would be 11.0.0.0 .
12. Keep working on issues if new appear.
13. You may download and use a Windows iso to figure out functionality of programs and libraries.
14. Features and bugs must be automatically pushed to GitHub.
15. After each update, install wine-ai to the system.
16. It must always succeed while using ```./configure``` and ```make install```. If there are any errors, they must be solved immediately.
17. Other official wine forks may be inspected for fixes and features.
18. Make sure that the project is always ready to be published on ArchLinux User Repository.
19. Keep code easily readable, even if it means using longer variable and function names.
20. This file may be included in to the GitHub repisitory wine-ai.



## graphify

This project has a knowledge graph at graphify-out/ with god nodes, community structure, and cross-file relationships.

Rules:
- When graphify-out/graph.json exists, run `graphify query "<question>"` before your first grep, search or source-file read for a codebase question, and put this rule in every subagent prompt that explores code. Read raw files only for lines the graph or an earlier read already located. Use `graphify path "<A>" "<B>"` for relationships and `graphify explain "<concept>"` for focused concepts. When the answer is under a Markdown heading, `graphify section "<heading>"` prints that section's text, so the .md need not be opened. These return a scoped subgraph, usually much smaller than GRAPH_REPORT.md or raw grep output.
- If graphify-out/wiki/index.md exists, use it for broad navigation instead of raw source browsing.
- Read graphify-out/GRAPH_REPORT.md only for broad architecture review or when query/path/explain do not surface enough context.
- After modifying code, run `graphify-wine update .` to keep the graph current (AST-only, no API cost). Never plain `graphify update .`: it skips the local Wine patch, drops the .spec/.idl/Makefile.in nodes, and the shrink guard then refuses to write (see PROGRESS.md).
- A committed graphify-out/graph.json is rewritten whole on every build, so a large diff to it in a pull request is expected. Do not flag it as churn or suggest skipping the graph rebuild or its hooks.
