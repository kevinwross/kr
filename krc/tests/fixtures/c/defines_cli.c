/* Command-line macro definitions (krc -D). The driver rows preprocess this
   file and look for the replacement token, so a definition that never reached
   the preprocessor leaves the macro name visible and the row fails. */
int valueless = KRC_CLI_VALUELESS;
int valued = KRC_CLI_VALUE;
int first = KRC_CLI_FIRST;
int second = KRC_CLI_SECOND;
