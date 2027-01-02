struct buffer {
  int *WEAVEC_OWNED items;
  int count;
};
enum { SHRINK, REPLACE };
void look(const struct buffer *b, int i, int each);
void change(struct buffer *b, int how);
