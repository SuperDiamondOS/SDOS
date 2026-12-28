The scripts in this folder (*.envscr) set environment variables. They run in the order of
their names whenever SDOS starts, and with ENV RELOAD. ENV TEST FILE tries one out.

    # comment
    NAME = value            $OTHER and ${OTHER} are replaced, $$ is a dollar sign
    NAME ?= value           only if NAME has no value yet
    PATH += /folder         adds to a list separated by ':'      PATH =+ /folder: at the front
    unset NAME
    print text
    if exists /mnt/GAMES    or: if NAME, if $A == $B, if $A != $B, if not ...
        GAMES = /mnt/GAMES
    else
        GAMES = /home
    end
