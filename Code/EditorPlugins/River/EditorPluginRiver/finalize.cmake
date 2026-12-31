if (TARGET Editor AND TARGET EditorPluginRiver)

    # Make sure this project is built when the Editor is built
    add_dependencies(Editor EditorPluginRiver)

endif()
