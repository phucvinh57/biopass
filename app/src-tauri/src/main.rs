fn main() {
    if std::env::args()
        .skip(1)
        .any(|a| a == "--version" || a == "-v")
    {
        println!("{}", env!("CARGO_PKG_VERSION"));
        return;
    }
    biopass_lib::run()
}
