fn main() {
    #[cfg(windows)]
    {
        let _ = embed_resource::compile("amberplay.rc", embed_resource::NONE);
    }
}
