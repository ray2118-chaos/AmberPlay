fn main() {
    #[cfg(windows)]
    {
        embed_resource::compile("amberplay.rc", embed_resource::NONE);
    }
}
