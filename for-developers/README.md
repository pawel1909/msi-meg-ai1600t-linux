# For developers

Start here if you want to change, port or reuse this project.

| You want to… | Read |
|---|---|
| find the code responsible for something | [KEY_FILES.md](KEY_FILES.md) |
| run it on another distribution, desktop, OS or PSU | [PORTING.md](PORTING.md) |
| read the PSU from your own program | [USING_IN_YOUR_PROJECT.md](USING_IN_YOUR_PROJECT.md) |
| let an AI assistant work with it | [LLM_INSTRUCTIONS.md](LLM_INSTRUCTIONS.md) |

Three things to know first:

1. **Only Arch Linux was tested.** Everything about other systems in this folder
   is a plan based on the code, not a tested recipe.
2. **The frame layout is a hypothesis** that gives plausible values on one real
   MEG Ai1600T ([protocol](../docs/PROTOCOL_AI1600T.md)).
3. **One process owns the USB interface.** Everything except `psud` should use
   the HTTP API.

You do not need the hardware: the [simulator](../docs/TESTING.md) runs the whole
stack.

The project was created with the help of Claude Opus (Anthropic).
