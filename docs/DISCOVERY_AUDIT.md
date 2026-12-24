# Public discovery audit, 24 December 2026

What a developer or coding agent can find today, and what this change adds but has **not** yet published or measured.

## Live visibility

One run per query with an agent search tool (Claude Code WebSearch, US only). This is not a Google or Bing ranking. Raw results are in [searches.json](evidence/discovery/searches.json).

| Query set | Returned links | MoolBase appeared |
| --- | --- | --- |
| 8 unbranded problem queries from P12 | 80 | in none |
| `MoolBase database` | 14 | no; a different project, MoonBase, ranked first |
| Branded, restricted to the two MoolBase domains | 10 | the repository, described as "(v1 RC3)", and repository pages; no site page |

The unbranded results were mostly research papers, other memory libraries and vendor pages. P16 separately found no MoolBase mention in 48 coding-agent answers.

## Staged content (not live, visibility unmeasured)

- [How to keep an agent's answer correct when its evidence changes](CORRECTED_EVIDENCE.md), with a runnable SQLite recipe.
- A README link to it.

Nothing here has been deployed or indexed. Do not count it as visibility. Rerun the same queries at least a few weeks after the content is publicly merged or published, and report both runs side by side.

## Site entry points (moolbase.rasvai.com)

Checked with HTTP requests and one browser view. The site source is not in this repository, so nothing below is changed here.

Present: `robots.txt` allowing all crawlers, a 16-page sitemap, `llms.txt`, `agents.md`, a JSON discovery manifest, install and developer guides, a browser Lab, and a replay of a real public incident.

| Finding | Evidence | Suggested change |
| --- | --- | --- |
| Canonical URLs redirect | 15 of 16 sitemap URLs end in `.html`, answer 307 to the extensionless URL, and that page names the `.html` URL as canonical | Make sitemap and canonical use the URL that answers 200, or stop redirecting |
| Thin metadata | No description on 10 of 16 sitemap pages; `og:title` on 2; structured data on none | Add a distinct description per page and `SoftwareSourceCode` data on the home page |
| The incident write-up is hard to find | The home page links the replay in the Evidence Lab, but the explanatory `REAL_INCIDENT` page is neither in the sitemap nor linked there | Add it to the sitemap and link it beside the replay |
| No comparison or problem page | Developer, agent, explore and learn pages mention neither SQLite nor Graphiti | Publish the corrected-evidence guide under a problem-worded title |
| `AGENTS.md` returns 404 | Only lowercase `agents.md` resolves | Add the uppercase path as an alias |

## Repository entry points

- Description, homepage and three topics (`agent-memory`, `ai-agents`, `database`) are set. Zero stars and forks, discussions off.
- A search listing still carries an older release description.
- Suggested, as settings changes for the owner: add topics such as `embedded-database`, `provenance` and `cpp`.

## Limits

No search console, server logs or referrer data for the site were available. A query that returns nothing from MoolBase shows absence in that run, not the cause of it. Inbound links were not measured.
