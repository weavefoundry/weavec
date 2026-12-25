// External global buffer of unknown size, indexed past its end (in its page, so that the read is no fault).
// XFAIL: the table is defined in a unit built without WeaveC (-fno-weavec): it has no redzone
// UNITS: c13_extern_impl.c
extern char shared_table[];
int main(void) { return shared_table[40]; } // TRAP
