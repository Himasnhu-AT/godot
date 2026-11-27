def can_build(env, platform):
    # Editor-only: the AI assistant, MCP server and MCP client live in the editor.
    return env.editor_build


def configure(env):
    pass


def get_doc_classes():
    # All classes are registered as internal classes in milestone 1, so no XML docs are required.
    return []


def get_doc_path():
    return "doc_classes"
