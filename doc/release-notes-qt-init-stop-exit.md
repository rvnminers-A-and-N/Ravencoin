Qt: a stop during start-up exits with 0
---------------------------------------

A `stop` call or a signal (SIGTERM, SIGINT) while the GUI is still starting, for example during the scan for
message channels, made the GUI exit with code 1, as if the start had failed, and it could leave while the node was
still shutting down. It now exits with 0, as the daemon does, and only once the shutdown has finished. Scripts and
service managers that stop the GUI early no longer see a failure. A start-up that fails for another reason still
exits with 1.
