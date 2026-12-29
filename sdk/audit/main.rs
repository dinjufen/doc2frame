fn main(){
    let mut args=std::env::args().skip(1);
    let src=args.next().expect("pptx");
    let dest=args.next().expect("output");
    let indices=args.map(|n|n.parse::<usize>().expect("1-based page")).collect::<Vec<_>>();
    let info=deckcore::audit::extract(&src,&indices);
    std::fs::write(dest,serde_json::to_vec(&info).unwrap()).unwrap();
}
