# Gene's n8n agent

An optional helper for Gene's harder questions. Gene posts the question to an n8n webhook, an n8n agent works it out with its tools, and the answer comes back as text for him to say out loud.

These files are templates. They contain no accounts, keys or addresses: you connect your own.

| File | What it is |
| --- | --- |
| `gene-agent.json` | The agent: instructions, tools and a $5 monthly budget cap. |
| `gene-asks-his-agent.json` | The workflow: webhook in, agent, reply out. |

Exported from n8n 3.7.6, where agents are still a preview feature, so the format may differ in other versions. The templates have not been test-imported into a fresh n8n.

## Set up

1. In n8n, create an agent and use **Import JSON** with `gene-agent.json`. Choose your own Anthropic credential for the model.
2. In the instructions, replace `YOUR_TIME_ZONE`.
3. Create a data table called `Gene memory` with one text column, `fact`. Select it in the **Remember a fact** and **Recall memory** tools.
4. Open each tool you want and select your own credential. Delete the tools you don't want.
   - Google: Gmail, Google Calendar, Google Tasks and YouTube each need an OAuth credential.
   - OpenWeatherMap: an API key.
   - GitHub: a fine-grained token with read access to Metadata, Contents, Issues and Pull requests. In **GitHub organization overview**, replace `YOUR_GITHUB_ORG` and use a token whose resource owner is that organization, or delete the tool.
5. Publish the agent.
6. Create a workflow, import `gene-asks-his-agent.json`, and select your agent in the **Gene Agent** node.
7. On the **Gene asks** webhook, create a Header Auth credential with a long random value, then publish the workflow.

## Calling it

```
POST https://<your-n8n>/webhook/gene
<your header name>: <your secret>

{"text": "What should I plan for this weekend?", "session": "any-id-for-this-conversation"}
```

It returns `{"reply": "..."}`. The Pi code that makes this call is not in the `software/pi/gene/` snapshot yet.

## Keep it private

- Use a private network such as Tailscale rather than opening n8n to the internet.
- A raw workflow export can include pinned test data: your webhook key and real conversations. Put raw exports in `software/n8n/private/`, which git ignores, and never commit them.
- The agent is told to ask before it posts, deletes or changes anything. That is an instruction, not a lock, so only connect accounts you are comfortable with it using.
