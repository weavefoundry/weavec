/// <reference types="astro/client" />
/// <reference types="@astrojs/starlight/locals" />

declare namespace App {
  interface Locals {
    /** The id of the current page's section in navigation.mjs. */
    section?: string;
  }
}
