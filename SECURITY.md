# Security policy

## Reporting a vulnerability

Report vulnerabilities privately via GitHub's "Report a vulnerability" button on
the [Security tab](https://github.com/moemcb/bot29/security) of this repository.
Please don't open public issues for security bugs.

Include the BOT-29 version, your Linux distribution, the compiler used, the
options you ran with, and steps to reproduce the problem. Remove personal or
private information from any output you send.

## Supported versions

| Version | Supported |
| --- | --- |
| 0.2.x | Yes |
| 0.1.x | No |

## Scope

In scope: security issues in the BOT-29 lite source code in this repository,
including memory-safety errors, unsafe handling of data from `/proc` or `/sys`,
terminal escape injection, exposure of the real hostname when the user has not
chosen to show it, failure to restore the terminal, and unexpected network access.

Out of scope: vulnerabilities in the Linux kernel, the C library or terminal
emulators (report these to the relevant project), and attacks that already
require control of the user's account.

## Bug bounty

There is no bug bounty. We are grateful for reports, but we do not offer payment
or rewards for them.
