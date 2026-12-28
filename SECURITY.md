# Security

Please report a security problem by email to contact@ruvrel.com. Do not open a
public issue for it. Do not send real keys, passwords or process dumps: a
description and the steps to repeat the problem are enough.

The tools read /proc and report. They use no network. Two of them, `likeit` and
`secretfd`, start the command you give them; their help says what that command
can see.
